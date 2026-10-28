#include "core/Client.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "utils/Logger.hpp"

// A client that neither sends nor receives anything for this long times out.
const double CLIENT_TIMEOUT_SECONDS = 60;
// One recv() reads at most this many bytes.
const size_t RECV_BUFFER_SIZE = 65536;

// TODO(phase 2, O2): the real HTTP layer replaces the fixed answer and this limit.
const char* const FIXED_BODY = "hello\n";
const size_t      MAX_REQUEST_HEAD_BYTES = 65536;

Client::Client(int fd, const ConnectionInfo& info, const std::vector<const ServerConfig*>& servers)
    : _fd(fd),
      _state(READING),
      _info(info),
      _servers(servers),
      _dispatcher(),
      _receiveBuffer(),
      _sendBuffer(),
      _sendOffset(0),
      _lastActivity(std::time(NULL)),
      _keepAlive(false),
      _hasPartialRequest(false)
{
}

Client::~Client()
{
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
    _lastActivity = std::time(NULL);
    _hasPartialRequest = true;
    _receiveBuffer.append(buffer, static_cast<size_t>(received));

    // Stage 1: every request gets the fixed answer once its headers ended.
    const std::string::size_type headEnd = _receiveBuffer.find("\r\n\r\n");
    if (headEnd != std::string::npos)
    {
        const std::string requestLine = receivedRequestLine();
        HttpResponse      response;
        response.setBody(FIXED_BODY, "text/plain");
        _receiveBuffer.erase(0, headEnd + 4);
        queueResponse(response, false, requestLine);
    }
    else if (_receiveBuffer.size() > MAX_REQUEST_HEAD_BYTES)
        _state = CLOSING;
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
    _sendBuffer.clear();
    _sendOffset = 0;
    _state = _keepAlive ? READING : CLOSING;
}

void Client::handleTimeout()
{
    // Part of a request came and the rest never did: answer 408 like nginx.
    if (_state == READING && _hasPartialRequest)
    {
        queueResponse(_dispatcher.makeError(408, NULL), false, receivedRequestLine());
        _lastActivity = std::time(NULL);   // the 408 gets a whole timeout to be sent
        return;
    }
    // An idle connection, or a client that does not read its response: just close.
    _state = CLOSING;
}

void Client::markClosing()
{
    _state = CLOSING;
}

bool Client::isTimedOut(std::time_t now) const
{
    return std::difftime(now, _lastActivity) >= CLIENT_TIMEOUT_SECONDS;
}

int Client::getFd() const
{
    return _fd;
}

Client::State Client::getState() const
{
    return _state;
}

// Logs the response and stores it: writeOnce() sends it over as many iterations as needed.
void Client::queueResponse(HttpResponse response, bool keepAlive, const std::string& requestLine)
{
    response.setKeepAlive(keepAlive);
    const size_t bodyBytes = response.isHeadOnly() ? 0 : response.getBody().size();
    Logger::access(_info.remoteAddress, requestLine, response.getStatus(), bodyBytes);
    _sendBuffer = response.serialize();
    _sendOffset = 0;
    _keepAlive = keepAlive;
    _hasPartialRequest = false;
    _state = WRITING;
}

// Stage 1: the first line that arrived ("GET / HTTP/1.1"), or "-" while it is not complete.
std::string Client::receivedRequestLine() const
{
    const std::string::size_type lineEnd = _receiveBuffer.find("\r\n");
    if (lineEnd == std::string::npos)
        return "-";
    return _receiveBuffer.substr(0, lineEnd);
}
