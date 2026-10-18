#include "core/Client.hpp"

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

// A client that neither sends nor receives anything for this long is disconnected.
const double CLIENT_TIMEOUT_SECONDS = 60;
// One recv() reads at most this many bytes.
const size_t RECV_BUFFER_SIZE = 65536;

// TODO(phase 2, O2): the real HTTP layer replaces the fixed answer and this limit.
const char* const FIXED_RESPONSE =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/plain\r\n"
    "Content-Length: 6\r\n"
    "Connection: close\r\n"
    "\r\n"
    "hello\n";
const size_t MAX_REQUEST_HEAD_BYTES = 65536;

Client::Client(int fd, const ConnectionInfo& info, const std::vector<const ServerConfig*>& servers)
    : _fd(fd),
      _state(READING),
      _info(info),
      _servers(servers),
      _receiveBuffer(),
      _sendBuffer(),
      _sendOffset(0),
      _lastActivity(std::time(NULL)),
      _keepAlive(false)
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
    _receiveBuffer.append(buffer, static_cast<size_t>(received));

    // Stage 1: every request gets the fixed answer once its headers ended.
    const std::string::size_type headEnd = _receiveBuffer.find("\r\n\r\n");
    if (headEnd != std::string::npos)
    {
        _receiveBuffer.erase(0, headEnd + 4);
        queueResponse(FIXED_RESPONSE, false);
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

// Only stores the response: writeOnce() sends it over as many iterations as needed.
void Client::queueResponse(const std::string& response, bool keepAlive)
{
    _sendBuffer = response;
    _sendOffset = 0;
    _keepAlive = keepAlive;
    _state = WRITING;
}
