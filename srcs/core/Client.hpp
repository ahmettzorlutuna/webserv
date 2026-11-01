#ifndef CLIENT_HPP
#define CLIENT_HPP

#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

#include "config/ServerConfig.hpp"
#include "http/ConnectionInfo.hpp"
#include "http/HttpResponse.hpp"
#include "http/RequestDispatcher.hpp"
#include "http/RequestParser.hpp"
#include "http/Router.hpp"

// One client connection (nginx's ngx_connection_t). ServerManager calls
// readOnce() or writeOnce() only after poll() reported the socket ready,
// and at most one of them per loop iteration.
class Client
{
public:
    enum State
    {
        READING,    // receiving a request (POLLIN)
        WRITING,    // sending the response (POLLOUT)
        DRAINING,   // the answer to a refused request is out: dropping the rest (POLLIN)
        CLOSING     // deleted at the end of the loop iteration
    };

    Client(int fd, const ConnectionInfo& info, const std::vector<const ServerConfig*>& servers);
    ~Client();   // closes the socket

    void  readOnce();        // exactly one recv()
    void  writeOnce();       // exactly one send()
    void  handleTimeout();   // 408 for a half-received request, otherwise just close
    void  markClosing();
    bool  isTimedOut(std::time_t now) const;
    int   getFd() const;
    State getState() const;

private:
    Client(const Client& other);             // owns a file descriptor: not copyable
    Client& operator=(const Client& other);

    void        processRequest();
    void        startNextRequest();
    void        startDraining();
    void        queueContinue();
    void        queueResponse(HttpResponse response, bool keepAlive);
    std::string requestLine() const;

    int                              _fd;
    State                            _state;
    ConnectionInfo                   _info;
    std::vector<const ServerConfig*> _servers;         // Router candidates: the servers of the address
    RequestParser                    _parser;
    RouteResult                      _route;           // set once the headers of the request are in
    RequestDispatcher                _dispatcher;
    std::string                      _sendBuffer;
    size_t                           _sendOffset;      // bytes of _sendBuffer already sent
    std::time_t                      _lastActivity;    // last accept, recv or send
    bool                             _keepAlive;       // the connection stays open after this response
    bool                             _sendingContinue; // _sendBuffer holds "100 Continue", not the response
};

#endif
