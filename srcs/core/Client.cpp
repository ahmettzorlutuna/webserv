#include "core/Client.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "utils/Logger.hpp"
#include "utils/StringUtils.hpp"

// A client that neither sends nor receives anything for this long times out.
const double CLIENT_TIMEOUT_SECONDS = 60;
// The rest of a refused request is read and dropped for this long, then the connection closes.
const double DRAIN_TIMEOUT_SECONDS = 5;
// One recv() reads at most this many bytes.
const size_t RECV_BUFFER_SIZE = 65536;

namespace
{
    // The client waits for "100 Continue" before it sends the body. HTTP/1.0 has no such
    // answer, so there the header is ignored (RFC 9110, section 10.1.1).
    bool expectsContinue(const HttpRequest& request)
    {
        return request.getVersion() == "HTTP/1.1"
            && StringUtils::toLower(request.getHeader("Expect")) == "100-continue";
    }
}

Client::Client(int fd, const ConnectionInfo& info, const std::vector<const ServerConfig*>& servers,
               ICgiContext& cgiContext)
    : _fd(fd),
      _state(READING),
      _info(info),
      _servers(servers),
      _cgiContext(cgiContext),
      _parser(),
      _route(),
      _dispatcher(),
      _cgi(NULL),
      _sendBuffer(),
      _sendOffset(0),
      _lastActivity(std::time(NULL)),
      _keepAlive(false),
      _sendingContinue(false)
{
}

Client::~Client()
{
    stopCgi();
    close(_fd);
}

void Client::readOnce()
{
    char          buffer[RECV_BUFFER_SIZE];
    const ssize_t received = recv(_fd, buffer, sizeof(buffer), 0);
    if (received <= 0)   // 0: the client closed the connection, -1: error (errno is not read)
    {
        _state = CLOSING;
        return;
    }
    if (_state == DRAINING)
        return;   // dropped, and it does not move the deadline of a client that keeps sending
    _lastActivity = std::time(NULL);
    _parser.append(buffer, static_cast<size_t>(received));
    processRequest();
}

void Client::writeOnce()
{
    const ssize_t sent = send(_fd, _sendBuffer.data() + _sendOffset, _sendBuffer.size() - _sendOffset, 0);
    if (sent <= 0)   // -1: the client is gone or the socket failed (errno is not read)
    {
        _state = CLOSING;
        return;
    }
    _lastActivity = std::time(NULL);
    _sendOffset += static_cast<size_t>(sent);
    if (_sendOffset < _sendBuffer.size())
        return;   // the rest is sent in the next iterations
    std::string().swap(_sendBuffer);   // clear() would keep a big response in memory
    _sendOffset = 0;
    if (_sendingContinue)
    {
        _sendingContinue = false;
        _state = READING;   // now the body comes
    }
    else if (_keepAlive)
        startNextRequest();
    else if (_parser.getErrorStatus() != 0)
        startDraining();
    else
        _state = CLOSING;
}

void Client::handleTimeout()
{
    // The script was silent for too long: it is killed and the answer is 504, like nginx
    // when its upstream does not answer in time.
    if (_state == CGI)
    {
        Logger::error("CGI timed out, client: " + _info.remoteAddress);
        stopCgi();
        HttpResponse timeout = _dispatcher.makeError(504, _route.location);
        queueResponse(timeout, _parser.getRequest().isKeepAlive());
        return;
    }
    // Part of a request came and the rest never did: answer 408 like nginx.
    if (_state == READING && !_parser.isIdle())
    {
        HttpResponse timeout = _dispatcher.makeError(408, _route.location);
        queueResponse(timeout, false);
        return;
    }
    // An idle connection, a client that does not read its response, or the end of draining:
    // just close.
    _state = CLOSING;
}

void Client::markClosing()
{
    _state = CLOSING;
}

bool Client::isTimedOut(std::time_t now) const
{
    if (_cgi != NULL)
        return _cgi->hasTimedOut(now);   // while a CGI runs, its own (shorter) limit counts
    const double limit = (_state == DRAINING) ? DRAIN_TIMEOUT_SECONDS : CLIENT_TIMEOUT_SECONDS;
    return std::difftime(now, _lastActivity) >= limit;
}

int Client::getFd() const
{
    return _fd;
}

Client::State Client::getState() const
{
    return _state;
}

int Client::getCgiStdinFd() const
{
    return (_cgi != NULL) ? _cgi->getStdinFd() : -1;
}

int Client::getCgiStdoutFd() const
{
    return (_cgi != NULL) ? _cgi->getStdoutFd() : -1;
}

// Any event of a pipe: POLLOUT or POLLERR on stdin, POLLIN or POLLHUP on stdout (see
// CgiProcess). A pipe closes only here, in its own event; finishCgi() closes the rest later.
void Client::handleCgiEvent(int pipeFd)
{
    if (_cgi == NULL)
        return;
    if (pipeFd == _cgi->getStdinFd())
        _cgi->writeOnce();
    else if (pipeFd == _cgi->getStdoutFd())
        _cgi->readOnce();
}

bool Client::isCgiDone() const
{
    return _cgi != NULL && _cgi->isFinished();
}

// The output becomes the response, or an error when it is no valid CGI answer: an empty
// output too (a script that crashed, one that wrote too much, or one that does not exist).
// The output is moved from the CGI into the response: it may be big, and is never copied.
void Client::finishCgi()
{
    if (!isCgiDone())
        return;
    std::string output;
    _cgi->takeOutput(output);
    stopCgi();
    HttpResponse response = _dispatcher.fromCgiOutput(output, _route);
    queueResponse(response, _parser.getRequest().isKeepAlive());
}

// Parses what has arrived so far and, once the request is complete, queues its answer.
// Parsing does no I/O: after routing it goes on at once, without waiting for poll().
void Client::processRequest()
{
    RequestParser::Status status = _parser.parse();
    if (status == RequestParser::HEADERS_DONE)
    {
        // The headers choose the server and the location, and so the body limit (413).
        _route = Router::resolve(_servers, _parser.getRequest());
        if (_route.location != NULL)
            _parser.setBodyLimit(_route.location->getClientMaxBodySize());
        status = _parser.parse();
        // Only now: a body over the limit gets its 413 without having to be sent first.
        if (status == RequestParser::NEED_MORE && expectsContinue(_parser.getRequest()))
            queueContinue();
    }
    if (status == RequestParser::FAILED)
    {
        // An invalid request: the bytes after it cannot be trusted, so the connection closes.
        // Before the headers are in, _route.location is NULL and the default page is used.
        HttpResponse refused = _dispatcher.makeError(_parser.getErrorStatus(), _route.location);
        queueResponse(refused, false);
        return;
    }
    if (status != RequestParser::DONE)
        return;   // NEED_MORE: the next recv() brings the rest
    DispatchResult result = _dispatcher.dispatch(_parser.getRequest(), _route, _info);
    if (result.startCgi)
        startCgi(result.cgi);
    else
        queueResponse(result.response, _parser.getRequest().isKeepAlive());
}

// The output of the script will be the response (see finishCgi()). If it cannot even start
// (no fds or processes left), the answer is 500 at once; start() logs why.
// The body of the request moves to the CGI, which writes it to the script: nothing else
// needs it any more, and a big body is never held twice.
void Client::startCgi(const CgiRequest& request)
{
    const std::vector<int> serverFds = _cgiContext.getServerFds();
    std::string            body;
    _parser.takeBody(body);
    _cgi = new CgiProcess(request, body);
    if (!_cgi->start(serverFds))
    {
        stopCgi();
        HttpResponse failed = _dispatcher.makeError(500, _route.location);
        queueResponse(failed, _parser.getRequest().isKeepAlive());
        return;
    }
    _state = CGI;
}

// SIGKILL does nothing to a CGI that already exited, and stops one that still runs (timeout,
// client gone). Its pid is handed over to be reaped, and its pipes close.
void Client::stopCgi()
{
    if (_cgi == NULL)
        return;
    _cgiContext.reapLater(_cgi->terminate());
    delete _cgi;
    _cgi = NULL;
}

// The response of a keep-alive connection is out. The next request may already be in the
// parser (pipelining): it is handled now, because parsing does no I/O and needs no poll().
void Client::startNextRequest()
{
    _parser.reset();
    _route = RouteResult();
    _state = READING;
    processRequest();
}

// The parser refused the request, so the rest of it may still be on its way. close() with
// unread bytes would send a reset: the client fails in the middle of sending and may never
// read the answer. shutdown() ends only our side, like nginx's lingering close.
void Client::startDraining()
{
    shutdown(_fd, SHUT_WR);
    _state = DRAINING;
}

// An interim answer: it is not logged, and the request goes on when it is out.
void Client::queueContinue()
{
    _sendBuffer = "HTTP/1.1 100 Continue\r\n\r\n";
    _sendOffset = 0;
    _sendingContinue = true;
    _state = WRITING;
}

// Logs the response and stores it: writeOnce() sends it over as many iterations as needed.
// The caller's response is used as it is (its flags are set here), so its body is not copied.
void Client::queueResponse(HttpResponse& response, bool keepAlive)
{
    // The answer to HEAD never has a body, whatever made it: a CGI, a parser error, a timeout.
    if (_parser.getRequest().getMethod() == "HEAD")
        response.setHeadOnly(true);
    response.setKeepAlive(keepAlive);
    const size_t bodyBytes = response.isHeadOnly() ? 0 : response.getBody().size();
    Logger::access(_info.remoteAddress, requestLine(), response.getStatus(), bodyBytes);
    response.serialize().swap(_sendBuffer);   // an assignment would copy the whole response
    _sendOffset = 0;
    _keepAlive = keepAlive;
    _lastActivity = std::time(NULL);   // the response gets a whole timeout to be sent
    _state = WRITING;
}

// "GET /a?x=1 HTTP/1.1" for the access log, or "-" while no valid request line has arrived.
std::string Client::requestLine() const
{
    const HttpRequest& request = _parser.getRequest();
    if (request.getMethod().empty())
        return "-";
    return request.getMethod() + " " + request.getUri() + " " + request.getVersion();
}
