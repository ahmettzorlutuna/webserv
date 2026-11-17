#ifndef SERVERMANAGER_HPP
#define SERVERMANAGER_HPP

#include <sys/types.h>

#include <map>
#include <vector>

#include "config/ServerConfig.hpp"
#include "core/Client.hpp"
#include "core/ICgiContext.hpp"
#include "core/ListenSocket.hpp"
#include "core/Poller.hpp"

// Owns the listening sockets and the clients and runs the event loop
// (nginx's ngx_cycle + ngx_process_events_and_timers). Every socket and
// every CGI pipe is watched by the single poll() of _poller.
class ServerManager : public ICgiContext
{
public:
    // Opens every listen address of the configuration; throws on failure.
    explicit ServerManager(const std::vector<ServerConfig>& servers);
    ~ServerManager();   // closes all clients (and stops their CGIs) and listening sockets

    void run();

    // ICgiContext: what the CGIs of the clients need from the server.
    std::vector<int> getServerFds() const;
    void             reapLater(pid_t pid);

private:
    ServerManager(const ServerManager& other);   // owns sockets: not copyable
    ServerManager& operator=(const ServerManager& other);

    void          setupListeners();
    ListenSocket* findListener(const ListenAddress& address) const;
    ListenSocket* openListener(const ListenAddress& address);

    void    buildPollSet();
    void    addCgiClient(Client& client);
    void    addCgiPipe(int fd, short events, Client& owner);
    void    dispatchEvents();
    Client* findClient(int fd) const;
    void    acceptClient(ListenSocket& listener);
    void    handleClientEvent(Client& client, short revents);
    void    finishCgis();
    void    handleTimeouts();
    void    removeClosedClients();
    void    reapChildren();
    void    waitForChildren();
    void    closeAll();

    const std::vector<ServerConfig> _servers;          // listeners and clients point into it
    std::map<int, ListenSocket*>    _listeners;        // fd -> listening socket
    std::map<int, Client*>          _clients;          // fd -> client
    std::map<int, Client*>          _cgiPipes;         // pipe fd -> the client of that CGI (polled ones)
    std::vector<pid_t>              _childrenToReap;   // stopped CGIs that waitpid() has not collected
    Poller                          _poller;
    bool                            _acceptFailed;     // the listeners sit out the next poll()
};

#endif
