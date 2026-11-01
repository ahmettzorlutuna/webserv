#ifndef SERVERMANAGER_HPP
#define SERVERMANAGER_HPP

#include <map>
#include <vector>

#include "config/ServerConfig.hpp"
#include "core/Client.hpp"
#include "core/ListenSocket.hpp"
#include "core/Poller.hpp"

// Owns the listening sockets and the clients and runs the event loop
// (nginx's ngx_cycle + ngx_process_events_and_timers). Every socket is
// watched by the single poll() of _poller.
class ServerManager
{
public:
    // Opens every listen address of the configuration; throws on failure.
    explicit ServerManager(const std::vector<ServerConfig>& servers);
    ~ServerManager();   // closes all clients and listening sockets

    void run();

private:
    ServerManager(const ServerManager& other);   // owns sockets: not copyable
    ServerManager& operator=(const ServerManager& other);

    void          setupListeners();
    ListenSocket* findListener(const ListenAddress& address) const;
    ListenSocket* openListener(const ListenAddress& address);

    void buildPollSet();
    void dispatchEvents();
    void acceptClient(ListenSocket& listener);
    void handleClientEvent(Client& client, short revents);
    void handleTimeouts();
    void removeClosedClients();
    void closeAll();

    const std::vector<ServerConfig> _servers;     // listeners and clients point into it
    std::map<int, ListenSocket*>    _listeners;   // fd -> listening socket
    std::map<int, Client*>          _clients;     // fd -> client
    Poller                          _poller;
    bool                            _acceptFailed;   // the listeners sit out the next poll()
};

#endif
