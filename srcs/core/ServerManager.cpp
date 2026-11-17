#include "core/ServerManager.hpp"

#include <sys/wait.h>
#include <unistd.h>

#include <cstddef>
#include <ctime>
#include <exception>

#include "core/Signals.hpp"
#include "utils/Logger.hpp"
#include "utils/StringUtils.hpp"

// poll() returns at least this often, so timeouts are checked even when nothing happens.
const int POLL_TIMEOUT_MS = 1000;
// A killed CGI exits within moments. Until it is reaped, poll() returns this often, so it
// does not show up as a zombie (<defunct>) for a whole POLL_TIMEOUT_MS.
const int REAP_TIMEOUT_MS = 10;

namespace
{
    // Runs when something failed, often because memory is out. A log line needs memory too:
    // without it the line is lost, but the server must go on.
    void logError(const std::exception& error)
    {
        try
        {
            Logger::error(error.what());
        }
        catch (const std::exception&)
        {
        }
    }
}

ServerManager::ServerManager(const std::vector<ServerConfig>& servers)
    : _servers(servers),
      _listeners(),
      _clients(),
      _cgiPipes(),
      _childrenToReap(),
      _poller(),
      _acceptFailed(false)
{
    // The destructor does not run when a constructor throws, so clean up here.
    try
    {
        setupListeners();
    }
    catch (...)
    {
        closeAll();
        throw;
    }
}

ServerManager::~ServerManager()
{
    closeAll();          // a deleted client stops its CGI and hands its pid over
    waitForChildren();
}

void ServerManager::run()
{
    // Ctrl+C or SIGTERM: poll() returns at once, the iteration ends and the loop stops.
    // The destructor then closes every socket.
    while (g_running)
    {
        buildPollSet();
        // The only poll() of the server.
        _poller.wait(_childrenToReap.empty() ? POLL_TIMEOUT_MS : REAP_TIMEOUT_MS);
        dispatchEvents();
        finishCgis();
        handleTimeouts();
        removeClosedClients();   // only here, so no fd is closed or reused during dispatch
        reapChildren();
    }
    Logger::notice("signal received, exiting");
}

// --- Startup ----------------------------------------------------------------

// One ListenSocket per host:port. Every server listening there is added to it
// in config order, so the first one is the default server of that address.
void ServerManager::setupListeners()
{
    for (size_t i = 0; i < _servers.size(); ++i)
    {
        const std::vector<ListenAddress>& addresses = _servers[i].getListens();
        for (size_t j = 0; j < addresses.size(); ++j)
        {
            ListenSocket* listener = findListener(addresses[j]);
            if (listener == NULL)
                listener = openListener(addresses[j]);
            listener->addServer(&_servers[i]);
        }
    }
}

ListenSocket* ServerManager::findListener(const ListenAddress& address) const
{
    for (std::map<int, ListenSocket*>::const_iterator it = _listeners.begin(); it != _listeners.end(); ++it)
    {
        const ListenAddress& existing = it->second->getAddress();
        if (existing.host == address.host && existing.port == address.port)
            return it->second;
    }
    return NULL;
}

ListenSocket* ServerManager::openListener(const ListenAddress& address)
{
    ListenSocket* listener = new ListenSocket(address);
    try
    {
        listener->open();
    }
    catch (...)
    {
        delete listener;
        throw;
    }
    _listeners[listener->getFd()] = listener;
    Logger::notice("listening on " + address.host + ":" + StringUtils::toString(address.port));
    return listener;
}

// --- Event loop -------------------------------------------------------------

// Rebuilt every iteration from the current state, so a closed fd is never polled.
void ServerManager::buildPollSet()
{
    // accept() fails when the fd limit is reached, and the waiting connection keeps the
    // listener readable: with POLLIN, poll() would return at once, again and again, at 100%
    // CPU. So after a failure one poll() waits for the clients or the timeout instead.
    const short listenerEvents = _acceptFailed ? 0 : POLLIN;
    _acceptFailed = false;
    _poller.clear();
    _cgiPipes.clear();
    try
    {
        for (std::map<int, ListenSocket*>::const_iterator it = _listeners.begin(); it != _listeners.end(); ++it)
            _poller.add(it->first, listenerEvents);
        for (std::map<int, Client*>::const_iterator it = _clients.begin(); it != _clients.end(); ++it)
        {
            const Client::State state = it->second->getState();
            if (state == Client::READING || state == Client::DRAINING)
                _poller.add(it->first, POLLIN);
            else if (state == Client::WRITING)
                _poller.add(it->first, POLLOUT);   // only while there is something to send
            else if (state == Client::CGI)
                addCgiClient(*it->second);
        }
    }
    catch (const std::exception& e)
    {
        // No memory for a longer list: poll() still runs with the fds that are in it, the
        // others get their turn in a later iteration.
        logError(e);
    }
}

// While its CGI runs, a client has up to three fds in the poll set: the pipes that are still
// open, and its socket with events 0, so that only a reset or an error is reported. Not POLLIN:
// a client that is done sending may shut down its side (ncat does) and still wait for the
// answer, and a pipelined request waits in the socket until its turn.
void ServerManager::addCgiClient(Client& client)
{
    _poller.add(client.getFd(), 0);
    addCgiPipe(client.getCgiStdinFd(), POLLOUT, client);   // the body still to write
    addCgiPipe(client.getCgiStdoutFd(), POLLIN, client);   // the output still to read
}

void ServerManager::addCgiPipe(int fd, short events, Client& owner)
{
    if (fd == -1)
        return;   // closed: nothing left to write or to read
    _cgiPipes[fd] = &owner;   // before add(): a polled pipe always has its owner
    _poller.add(fd, events);
}

// At most one accept(), recv(), send(), read() or write() for each ready fd.
void ServerManager::dispatchEvents()
{
    for (size_t i = 0; i < _poller.size(); ++i)
    {
        const short revents = _poller.getRevents(i);
        if (revents == 0)
            continue;
        const int                              fd = _poller.getFd(i);
        std::map<int, ListenSocket*>::iterator listener = _listeners.find(fd);
        Client* const                          client = findClient(fd);
        try
        {
            if (listener != _listeners.end() && (revents & POLLIN))
                acceptClient(*listener->second);
            else if (client != NULL && fd == client->getFd())
                handleClientEvent(*client, revents);
            else if (client != NULL)
                client->handleCgiEvent(fd);   // a pipe of its CGI
        }
        catch (const std::exception& e)
        {
            // One failing connection must never stop the server.
            if (client != NULL)
                client->markClosing();
            logError(e);
        }
    }
}

// The client of a polled fd: its socket or one of the pipes of its CGI. NULL for a listener.
Client* ServerManager::findClient(int fd) const
{
    std::map<int, Client*>::const_iterator it = _cgiPipes.find(fd);
    if (it == _cgiPipes.end())
    {
        it = _clients.find(fd);
        if (it == _clients.end())
            return NULL;
    }
    return it->second;
}

// The new client is polled from the next iteration on: its first recv() waits for poll() too.
void ServerManager::acceptClient(ListenSocket& listener)
{
    ConnectionInfo info;
    const int      fd = listener.acceptClient(info.remoteAddress);
    if (fd == -1)
    {
        _acceptFailed = true;
        return;
    }
    info.serverPort = listener.getAddress().port;

    Client* client = NULL;
    try
    {
        client = new Client(fd, info, listener.getServers(), *this);
        _clients[fd] = client;
    }
    catch (...)
    {
        // Out of memory: drop only this connection.
        if (client != NULL)
            delete client;   // closes fd
        else
            close(fd);
        throw;
    }
}

void ServerManager::handleClientEvent(Client& client, short revents)
{
    const Client::State state = client.getState();
    const bool          reading = (state == Client::READING || state == Client::DRAINING);
    if (revents & (POLLERR | POLLNVAL))
        client.markClosing();
    else if (reading && (revents & (POLLIN | POLLHUP)))
        client.readOnce();      // recv() returns 0 when the client hung up
    else if ((state == Client::WRITING || state == Client::CGI) && (revents & POLLHUP))
        client.markClosing();   // nobody is left to read the response (a CGI stops with it)
    else if (state == Client::WRITING && (revents & POLLOUT))
        client.writeOnce();
}

// A CGI whose whole output is in becomes the response. Not during dispatch: finishing closes
// both pipes, and the other one may still have an event waiting in this iteration.
void ServerManager::finishCgis()
{
    for (std::map<int, Client*>::iterator it = _clients.begin(); it != _clients.end(); ++it)
    {
        if (it->second->getState() != Client::CGI || !it->second->isCgiDone())
            continue;
        try
        {
            it->second->finishCgi();
        }
        catch (const std::exception& e)
        {
            // No memory for the response: closing frees what this client holds.
            it->second->markClosing();
            logError(e);
        }
    }
}

// A client that made no progress for too long, or whose CGI ran too long, gets 408 or 504 or
// is closed (see Client::handleTimeout).
void ServerManager::handleTimeouts()
{
    const std::time_t now = std::time(NULL);
    for (std::map<int, Client*>::iterator it = _clients.begin(); it != _clients.end(); ++it)
    {
        if (it->second->getState() == Client::CLOSING || !it->second->isTimedOut(now))
            continue;
        try
        {
            it->second->handleTimeout();
        }
        catch (const std::exception& e)
        {
            // No memory for the 408: closing frees what this client holds.
            it->second->markClosing();
            logError(e);
        }
    }
}

void ServerManager::removeClosedClients()
{
    std::map<int, Client*>::iterator it = _clients.begin();
    while (it != _clients.end())
    {
        if (it->second->getState() == Client::CLOSING)
        {
            delete it->second;   // closes the socket
            _clients.erase(it++);
        }
        else
            ++it;
    }
}

// --- CGI children -------------------------------------------------------------

// Every fd the server has open. The child of a new CGI closes them all: an inherited client
// socket would stay open after we close it, an inherited pipe would hide EOF from another CGI.
std::vector<int> ServerManager::getServerFds() const
{
    std::vector<int> fds;
    for (std::map<int, ListenSocket*>::const_iterator it = _listeners.begin(); it != _listeners.end(); ++it)
        fds.push_back(it->first);
    for (std::map<int, Client*>::const_iterator it = _clients.begin(); it != _clients.end(); ++it)
    {
        fds.push_back(it->first);
        if (it->second->getCgiStdinFd() != -1)
            fds.push_back(it->second->getCgiStdinFd());
        if (it->second->getCgiStdoutFd() != -1)
            fds.push_back(it->second->getCgiStdoutFd());
    }
    return fds;
}

void ServerManager::reapLater(pid_t pid)
{
    if (pid <= 0)
        return;   // the CGI never started
    try
    {
        _childrenToReap.push_back(pid);
    }
    catch (const std::exception&)
    {
        // No memory to remember it: wait now. It was killed, so it is gone in a moment.
        waitpid(pid, NULL, 0);
    }
}

// A stopped CGI stays a zombie until waitpid() collects it. WNOHANG: one that is still
// exiting is tried again in the next iteration.
void ServerManager::reapChildren()
{
    size_t i = 0;
    while (i < _childrenToReap.size())
    {
        if (waitpid(_childrenToReap[i], NULL, WNOHANG) == 0)
            ++i;
        else   // reaped, or -1: there is nothing left to wait for
            _childrenToReap.erase(_childrenToReap.begin() + i);
    }
}

// At shutdown: every CGI was killed, so this does not wait long.
void ServerManager::waitForChildren()
{
    for (size_t i = 0; i < _childrenToReap.size(); ++i)
        waitpid(_childrenToReap[i], NULL, 0);
    _childrenToReap.clear();
}

void ServerManager::closeAll()
{
    for (std::map<int, Client*>::iterator it = _clients.begin(); it != _clients.end(); ++it)
        delete it->second;
    _clients.clear();
    for (std::map<int, ListenSocket*>::iterator it = _listeners.begin(); it != _listeners.end(); ++it)
        delete it->second;
    _listeners.clear();
}
