#include "cgi/CgiProcess.hpp"

#include <cstddef>

// A CGI running longer than this is killed and answered with 504.
const std::time_t CGI_TIMEOUT_SECONDS = 10;

CgiProcess::CgiProcess(const CgiRequest& request)
    : _request(request),
      _pid(-1),
      _stdinFd(-1),
      _stdoutFd(-1),
      _output(),
      _startTime(std::time(NULL))
{
}

CgiProcess::~CgiProcess()
{
    // TODO(phase 3, core): close _stdinFd and _stdoutFd if they are still open.
}

bool CgiProcess::start()
{
    if (_request.interpreter.empty() || _request.scriptName.empty())
        return false;
    // TODO(phase 3, core): create both pipes and fork. In the child: dup2 the pipe
    // ends onto stdin/stdout, close every other fd, chdir(_request.workingDir),
    // execve(interpreter, scriptName) and std::exit(1) if execve fails.
    // In the parent: close the child's pipe ends, make our ends O_NONBLOCK.
    return false;
}

int CgiProcess::getStdinFd() const
{
    return _stdinFd;
}

int CgiProcess::getStdoutFd() const
{
    return _stdoutFd;
}

void CgiProcess::writeOnce()
{
    // TODO(phase 3, core): one write() of the body bytes not sent yet;
    // close stdin when everything is written or write() fails.
}

void CgiProcess::readOnce()
{
    // TODO(phase 3, core): one read() appended to _output; 0 (EOF) or -1 closes stdout.
}

bool CgiProcess::isFinished() const
{
    return _stdoutFd == -1;
}

bool CgiProcess::hasTimedOut(std::time_t now) const
{
    return now - _startTime >= CGI_TIMEOUT_SECONDS;
}

pid_t CgiProcess::terminate()
{
    // TODO(phase 3, core): kill(_pid, SIGKILL) while the process may still run.
    return _pid;
}

const std::string& CgiProcess::getOutput() const
{
    return _output;
}
