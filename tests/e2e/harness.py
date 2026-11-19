"""Harness of the end-to-end tests: runs the real webserv binary and talks HTTP to it.

A test class builds a small site in a temporary directory, writes a configuration file
for it and starts the server binary on free local ports. The tests then speak raw HTTP
over TCP, so they see exactly what curl or a browser would see.

Run all of them from the repository root, after `make`:
    python3 -m unittest discover -s tests/e2e -v

Only the standard library is used, and nothing newer than Python 3.8.

Environment variables:
    WEBSERV_BIN       the binary to test (default: ./webserv of the repository)
    WEBSERV_WRAPPER   a command put in front of it, e.g. "valgrind --leak-check=full"
    WEBSERV_PRELOAD   a shared library preloaded into the server only (tests/tools/iotrace.c);
                      IOTRACE_DIR, which that library reads, is handed to the server too
    WEBSERV_TMP       where the temporary sites are created (default: the system's)
    WEBSERV_PATIENCE  multiplies the timeouts of the harness (a slow wrapper needs it)
    WEBSERV_SLOW      1 runs the tests that wait for the 60 second timeouts
    WEBSERV_KEEP      1 keeps the temporary sites, to look at them after a failure
"""
import atexit
import ctypes
import os
import re
import shlex
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BINARY = os.environ.get("WEBSERV_BIN") or os.path.join(REPO_ROOT, "webserv")
PATIENCE = float(os.environ.get("WEBSERV_PATIENCE") or 1)
SLOW = os.environ.get("WEBSERV_SLOW") == "1"
KEEP = os.environ.get("WEBSERV_KEEP") == "1"
IS_LINUX = sys.platform.startswith("linux")
PYTHON = shutil.which("python3") or sys.executable
HOST = "127.0.0.1"

# The answers of the server are compared with these.
SERVER_NAME = "webserv/1.0"
DATE_FORMAT = re.compile(r"^(Mon|Tue|Wed|Thu|Fri|Sat|Sun), \d{2} "
                         r"(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec) \d{4} "
                         r"\d{2}:\d{2}:\d{2} GMT$")

slow = unittest.skipUnless(SLOW, "waits for a long timeout: set WEBSERV_SLOW=1")
linux_only = unittest.skipUnless(IS_LINUX, "reads /proc")
# valgrind keeps some descriptors for itself and closes every one a system call returns
# above its own limit: an accepted connection would be closed before the server saw it.
not_under_valgrind = unittest.skipIf("valgrind" in (os.environ.get("WEBSERV_WRAPPER") or ""),
                                     "valgrind changes what happens at the file descriptor limit")


def patient(seconds):
    return seconds * PATIENCE


def wait_until(condition, timeout, interval=0.02):
    """True as soon as condition() is true, False when `timeout` seconds went by first."""
    deadline = time.time() + patient(timeout)
    while time.time() < deadline:
        if condition():
            return True
        time.sleep(interval)
    return condition()


# --- Ports --------------------------------------------------------------------------

_port_cursor = [20000 + (os.getpid() * 13) % 10000]


def free_port():
    """A local port nothing listens on.

    The range is below the one the system picks client ports from: connecting to a
    client port that is not listening can connect a socket to itself, which would look
    like a server that answers.
    """
    for _ in range(10000):
        port = _port_cursor[0]
        _port_cursor[0] = 20000 + (port - 20000 + 1) % 10000
        probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            probe.bind((HOST, port))
            return port
        except OSError:
            continue
        finally:
            probe.close()
    raise RuntimeError("no free port between 20000 and 29999")


# --- HTTP ---------------------------------------------------------------------------

class HttpError(Exception):
    """The server did not send a complete, well-formed answer."""

    def __init__(self, message, data=b""):
        Exception.__init__(self, message)
        self.data = data      # what did arrive


class Closed(HttpError):
    """The server closed the connection before a complete answer."""


class TimedOut(HttpError):
    """No complete answer in time."""


class Response(object):
    def __init__(self, version, status, reason, headers, body, head):
        self.version = version
        self.status = status
        self.reason = reason
        self.headers = headers      # [(name, value)] in the order sent
        self.body = body
        self.head = head            # the raw status line and headers

    def all(self, name):
        name = name.lower()
        return [value for key, value in self.headers if key.lower() == name]

    def header(self, name, default=None):
        values = self.all(name)
        return values[0] if values else default

    def text(self):
        return self.body.decode("utf-8", "replace")

    def __repr__(self):
        return "<Response %d %s, %d body bytes>" % (self.status, self.reason, len(self.body))


def build_request(method, target, headers=None, body=None, version="HTTP/1.1", host="localhost"):
    """The bytes of a request. `headers` is a list of (name, value) or a dict.

    A Host header is added unless `host` is None or the headers have one; a
    Content-Length is added for a body unless the headers say how long it is.
    """
    if isinstance(headers, dict):
        headers = list(headers.items())
    headers = list(headers or [])
    names = [name.lower() for name, _ in headers]
    lines = ["%s %s %s" % (method, target, version)]
    if host is not None and "host" not in names:
        lines.append("Host: %s" % host)
    for name, value in headers:
        lines.append("%s: %s" % (name, value))
    if body is not None and "content-length" not in names and "transfer-encoding" not in names:
        lines.append("Content-Length: %d" % len(body))
    head = "\r\n".join(lines) + "\r\n\r\n"
    return head.encode("latin-1") + (body or b"")


def chunked(body, sizes=None, extension=b"", trailers=b""):
    """`body` in chunked transfer coding; `sizes` are the chunk sizes, repeated as needed."""
    sizes = list(sizes or [len(body) or 1])
    encoded = []
    offset = 0
    index = 0
    while offset < len(body):
        size = max(1, sizes[index % len(sizes)])
        piece = body[offset:offset + size]
        encoded.append(("%x" % len(piece)).encode("ascii") + extension + b"\r\n" + piece + b"\r\n")
        offset += len(piece)
        index += 1
    encoded.append(b"0\r\n" + trailers + b"\r\n")
    return b"".join(encoded)


def multipart(parts, boundary="----e2eBoundary7MA4YWxk"):
    """A multipart/form-data body and its Content-Type.

    `parts` is a list of (field name, file name or None, content, content type or None).
    """
    lines = []
    for name, filename, content, content_type in parts:
        disposition = 'form-data; name="%s"' % name
        if filename is not None:
            disposition += '; filename="%s"' % filename
        lines.append(("--%s\r\nContent-Disposition: %s\r\n" % (boundary, disposition)).encode("utf-8"))
        if content_type is not None:
            lines.append(("Content-Type: %s\r\n" % content_type).encode("ascii"))
        lines.append(b"\r\n" + content + b"\r\n")
    lines.append(("--%s--\r\n" % boundary).encode("ascii"))
    return b"".join(lines), "multipart/form-data; boundary=%s" % boundary


class Connection(object):
    """One TCP connection to the server; answers are read one at a time."""

    def __init__(self, port, timeout=5.0, host=HOST):
        self.timeout = patient(timeout)
        self.sock = socket.create_connection((host, port), timeout=self.timeout)
        self.buffer = b""
        self.peer_closed = False

    def __enter__(self):
        return self

    def __exit__(self, *unused):
        self.close()

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def send(self, data):
        self.sock.sendall(data)

    def send_slowly(self, data, piece=1, delay=0.0):
        """Sends `data` in pieces of `piece` bytes, each in its own TCP segment."""
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        for offset in range(0, len(data), piece):
            self.sock.sendall(data[offset:offset + piece])
            if delay:
                time.sleep(delay)

    def half_close(self):
        """Ends our side only, like `nc` does at the end of its input."""
        self.sock.shutdown(socket.SHUT_WR)

    def reset(self):
        """Closes with a TCP reset instead of a normal end."""
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
        self.sock.close()

    def _receive(self, deadline):
        """Appends what arrives to the buffer; False once the server closed."""
        if self.peer_closed:
            return False
        remaining = deadline - time.time()
        if remaining <= 0:
            raise TimedOut("no complete answer in time", self.buffer)
        self.sock.settimeout(remaining)
        try:
            data = self.sock.recv(65536)
        except socket.timeout:
            raise TimedOut("no complete answer in time", self.buffer)
        except ConnectionResetError:
            raise Closed("connection reset by the server", self.buffer)
        if not data:
            self.peer_closed = True
            return False
        self.buffer += data
        return True

    def _take(self, size, deadline):
        while len(self.buffer) < size:
            if not self._receive(deadline):
                raise Closed("closed after %d of %d body bytes" % (len(self.buffer), size), self.buffer)
        data, self.buffer = self.buffer[:size], self.buffer[size:]
        return data

    def _take_line(self, deadline):
        while b"\r\n" not in self.buffer:
            if not self._receive(deadline):
                raise Closed("closed inside a line", self.buffer)
        line, self.buffer = self.buffer.split(b"\r\n", 1)
        return line

    def read_response(self, method="GET", timeout=None):
        """The next answer. An interim answer (100 Continue) is returned like any other."""
        deadline = time.time() + (patient(timeout) if timeout is not None else self.timeout)
        while b"\r\n\r\n" not in self.buffer:
            if not self._receive(deadline):
                if not self.buffer:
                    raise Closed("closed without an answer")
                raise Closed("closed inside the headers", self.buffer)
        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        lines = head.decode("latin-1").split("\r\n")
        match = re.match(r"^(HTTP/\d\.\d) (\d{3}) (.*)$", lines[0])
        if match is None:
            raise HttpError("bad status line: %r" % lines[0], head)
        version, status, reason = match.group(1), int(match.group(2)), match.group(3)
        headers = []
        for line in lines[1:]:
            if ":" not in line:
                raise HttpError("bad header line: %r" % line, head)
            name, value = line.split(":", 1)
            headers.append((name, value.strip()))
        response = Response(version, status, reason, headers, b"", head)
        if method == "HEAD" or status < 200 or status in (204, 304):
            return response
        if (response.header("Transfer-Encoding") or "").lower() == "chunked":
            body = []
            while True:
                size = int(self._take_line(deadline).split(b";")[0], 16)
                if size == 0:
                    while self._take_line(deadline):
                        pass
                    break
                body.append(self._take(size, deadline))
                self._take(2, deadline)
            response.body = b"".join(body)
        elif response.header("Content-Length") is not None:
            response.body = self._take(int(response.header("Content-Length")), deadline)
        else:
            while self._receive(deadline):
                pass
            response.body, self.buffer = self.buffer, b""
        return response

    def request(self, method, target, headers=None, body=None, version="HTTP/1.1",
                host="localhost", timeout=None):
        self.send(build_request(method, target, headers, body, version, host))
        return self.read_response(method, timeout)

    def read_all(self, timeout=None):
        """Every byte until the server closes; what arrived so far if it does not."""
        deadline = time.time() + (patient(timeout) if timeout is not None else self.timeout)
        try:
            while self._receive(deadline):
                pass
        except HttpError:
            pass
        data, self.buffer = self.buffer, b""
        return data

    def wait_closed(self, timeout=None):
        """True when the server closes the connection in time (answers before it are kept)."""
        deadline = time.time() + (patient(timeout) if timeout is not None else self.timeout)
        try:
            while self._receive(deadline):
                pass
        except TimedOut:
            return False
        except Closed:
            return True
        return True


def check_invariants(response, method="GET"):
    """Rules every answer of this server follows, whatever the request was.

    Returns the list of the rules that are broken; an empty list is a well-formed answer.
    """
    problems = []
    if response.version != "HTTP/1.1":
        problems.append("status line version is %s" % response.version)
    if response.status < 200:
        return problems         # an interim answer has nothing else
    if response.all("Server") != [SERVER_NAME]:
        problems.append("Server header: %r" % response.all("Server"))
    dates = response.all("Date")
    if len(dates) != 1 or not DATE_FORMAT.match(dates[0]):
        problems.append("Date header: %r" % dates)
    if response.all("Connection") not in (["keep-alive"], ["close"]):
        problems.append("Connection header: %r" % response.all("Connection"))
    lengths = response.all("Content-Length")
    if response.status == 204:
        if lengths or response.body:
            problems.append("204 with a Content-Length or a body")
    elif len(lengths) != 1 or not lengths[0].isdigit():
        problems.append("Content-Length header: %r" % lengths)
    elif method != "HEAD" and int(lengths[0]) != len(response.body):
        problems.append("Content-Length %s but %d body bytes" % (lengths[0], len(response.body)))
    if response.all("Transfer-Encoding"):
        problems.append("Transfer-Encoding in an answer")
    if response.body and not response.all("Content-Type"):
        problems.append("a body without Content-Type")
    if response.status == 405 and not response.all("Allow"):
        problems.append("405 without Allow")
    if response.status in (201, 301, 302, 303, 307, 308) and not response.all("Location"):
        problems.append("%d without Location" % response.status)
    return problems


# --- The site and the server -----------------------------------------------------------

DEFAULT_FILES = {
    "www/main/index.html": "<html><body><h1>main site</h1></body></html>\n",
    "www/main/probe.txt": "alive\n",
    "www/main/empty.html": "",
    "www/main/about.html": "<html><body>about</body></html>\n",
    "www/main/style.css": "body { color: black; }\n",
    "www/main/get-only/index.html": "<html><body>only GET</body></html>\n",
    "www/main/docs/index.html": "<html><body>docs index</body></html>\n",
    "www/main/docs/a.txt": "file a\n",
    "www/main/docs/sub/b.txt": "file b\n",
    "www/main/listing/one.txt": "1\n",
    "www/main/listing/two words.txt": "2\n",
    "www/main/listing/sub/three.txt": "3\n",
    "www/main/no-index/file.txt": "a directory without an index file\n",
    "www/main/errors/404.html": "<html><body>custom 404 page</body></html>\n",
    "www/main/uploads/.keep": "",
    "www/second/index.html": "<html><body><h1>second site</h1></body></html>\n",
    "www/kapouet/pouic/toto/pouet": "the subject's example file\n",
}

DEFAULT_CONFIG = """\
# Main site
server {{
    listen {host}:{port};
    server_name localhost;
    root {root}/www/main;
    index index.html;
    client_max_body_size 1m;
    error_page 404 /errors/404.html;
    error_page 500 502 503 504 /errors/50x.html;

    location / {{
        allow_methods GET HEAD;
    }}
    # Like "/" of the 42 tester: GET and nothing else, not even HEAD.
    location /get-only {{
        allow_methods GET;
    }}
    # No allow_methods: GET and HEAD.
    location /listing {{
        autoindex on;
    }}
    location /uploads {{
        allow_methods GET HEAD POST DELETE;
        upload_store {root}/www/main/uploads;
        autoindex on;
    }}
    location /old-page {{
        return 301 /;
    }}
    location /kapouet {{
        alias {root}/www/kapouet;
    }}
    location /cgi-bin {{
        allow_methods GET HEAD POST;
        cgi .py {python};
    }}
{extra_locations}}}

# Virtual host: same address, another name
server {{
    listen {host}:{port};
    server_name example.com;
    root {root}/www/second;
}}

# Second site on its own port
server {{
    listen {host}:{second_port};
    root {root}/www/second;
}}
{extra_servers}"""


class Site(object):
    """The files of the test sites and the configuration of the server, in a temporary directory."""

    def __init__(self):
        self.root = tempfile.mkdtemp(prefix="webserv_e2e_", dir=os.environ.get("WEBSERV_TMP") or None)
        self.port = free_port()
        self.second_port = free_port()
        self.extra_locations = ""       # more `location` blocks for the main server
        self.extra_servers = ""         # more `server` blocks
        self.config_text = None         # set it to replace the whole configuration
        for relative, content in DEFAULT_FILES.items():
            self.write(relative, content)
        scripts = os.path.join(REPO_ROOT, "www", "main", "cgi-bin")
        for name in sorted(os.listdir(scripts)):
            shutil.copy(os.path.join(scripts, name), self.path("www/main/cgi-bin", name, make_parent=True))

    def path(self, *parts, **options):
        full = os.path.join(self.root, *parts)
        if options.get("make_parent"):
            parent = os.path.dirname(full)
            if not os.path.isdir(parent):
                os.makedirs(parent)
        return full

    def write(self, relative, content, mode=None):
        """Creates a file of the site; `content` is text or bytes."""
        full = self.path(relative, make_parent=True)
        if not isinstance(content, bytes):
            content = content.encode("utf-8")
        with open(full, "wb") as stream:
            stream.write(content)
        if mode is not None:
            os.chmod(full, mode)
        return full

    def read(self, relative):
        with open(self.path(relative), "rb") as stream:
            return stream.read()

    def script(self, name, source):
        """Adds a CGI script to /cgi-bin."""
        return self.write("www/main/cgi-bin/" + name, source)

    def render(self, text):
        return text.format(host=HOST, port=self.port, second_port=self.second_port, root=self.root,
                           python=PYTHON, extra_locations=self.extra_locations,
                           extra_servers=self.extra_servers)

    def config_text_rendered(self):
        return self.render(self.config_text if self.config_text is not None else DEFAULT_CONFIG)

    def config_path(self):
        return self.write("webserv.conf", self.config_text_rendered())

    def start_server(self, **options):
        server = Server(self.config_path(), self.root, **options)
        server.start()
        # Both ports, when the configuration uses both: a test that counts the descriptors
        # of the server must not start while the second socket is still being opened.
        ports = [self.port]
        if "%s:%d;" % (HOST, self.second_port) in self.config_text_rendered():
            ports.append(self.second_port)
        server.wait_ready(ports)
        return server

    def remove(self):
        if not KEEP:
            # A test may have taken permissions away from a directory.
            for directory, _, _ in os.walk(self.root):
                os.chmod(directory, 0o700)
            shutil.rmtree(self.root, ignore_errors=True)


class Server(object):
    """The webserv process under test."""

    def __init__(self, config_path, directory, fd_limit=None, arguments=None, environment=None):
        self.config_path = config_path
        self.directory = directory
        self.fd_limit = fd_limit
        self.arguments = arguments      # replaces [config_path] on the command line
        self.environment = environment
        self.process = None
        self.access_log_path = os.path.join(directory, "access.log")    # its stdout
        self.error_log_path = os.path.join(directory, "error.log")      # its stderr

    def start(self):
        command = shlex.split(os.environ.get("WEBSERV_WRAPPER") or "") + [BINARY]
        command += self.arguments if self.arguments is not None else [self.config_path]
        environment = dict(os.environ if self.environment is None else self.environment)
        if os.environ.get("WEBSERV_PRELOAD"):
            environment["LD_PRELOAD"] = os.environ["WEBSERV_PRELOAD"]
            if os.environ.get("IOTRACE_DIR"):           # also for a test with its own environment
                environment["IOTRACE_DIR"] = os.environ["IOTRACE_DIR"]
        limit = self.fd_limit

        def before_exec():
            if limit is not None:
                import resource
                resource.setrlimit(resource.RLIMIT_NOFILE, (limit, limit))
            _die_with_the_tests()

        # Its output goes to files, never to a pipe: a pipe nobody reads would block the server.
        with open(self.access_log_path, "ab") as out, open(self.error_log_path, "ab") as err:
            self.process = subprocess.Popen(command, cwd=self.directory, stdin=subprocess.DEVNULL,
                                            stdout=out, stderr=err, env=environment,
                                            start_new_session=True, preexec_fn=before_exec)
        _started.append(self)

    @property
    def pid(self):
        return self.process.pid

    def is_alive(self):
        return self.process is not None and self.process.poll() is None

    def wait_ready(self, ports, timeout=5.0):
        """Returns once every port accepts connections; raises when the server exits instead."""
        deadline = time.time() + patient(timeout)
        waiting = list(ports)
        while waiting:
            if not self.is_alive():
                raise RuntimeError("the server exited at startup with status %r:\n%s"
                                   % (self.process.returncode, self.error_log()))
            try:
                socket.create_connection((HOST, waiting[0]), timeout=0.5).close()
                waiting.pop(0)
            except OSError:
                if time.time() > deadline:
                    self.kill()
                    raise RuntimeError("the server does not listen on port %d:\n%s"
                                       % (waiting[0], self.error_log()))
                time.sleep(0.02)

    def signal(self, number):
        self.process.send_signal(number)

    def stop(self, timeout=5.0):
        """Asks the server to stop (Ctrl+C) and returns its exit status."""
        if self.is_alive():
            self.process.send_signal(signal.SIGINT)
            try:
                self.process.wait(timeout=patient(timeout))
            except subprocess.TimeoutExpired:
                self.kill()
                raise AssertionError("the server did not stop %.0f seconds after SIGINT"
                                     % patient(timeout))
        return self.process.returncode

    def kill(self):
        if self.is_alive():
            self.process.kill()
        self.process.wait()

    def exit_description(self):
        code = self.process.returncode
        if code is not None and code < 0:
            try:
                return "killed by %s" % signal.Signals(-code).name
            except ValueError:
                return "killed by signal %d" % -code
        return "exit status %r" % code

    def access_log(self):
        return _read_text(self.access_log_path)

    def error_log(self):
        return _read_text(self.error_log_path)

    # What follows reads /proc: None on a system without it.

    def open_fds(self):
        """The file descriptors the server has open, as a sorted list of numbers."""
        try:
            return sorted(int(name) for name in os.listdir("/proc/%d/fd" % self.pid))
        except OSError:
            return None

    def settled_fds(self, timeout=5.0):
        """open_fds() once it has stopped changing: the connections that only checked whether
        the server listens are closed by then."""
        last = self.open_fds()
        deadline = time.time() + patient(timeout)
        while last is not None and time.time() < deadline:
            time.sleep(0.1)
            now = self.open_fds()
            if now == last:
                break
            last = now
        return last

    def children(self):
        """The pids of the processes whose parent is the server (running CGIs and zombies)."""
        if not os.path.isdir("/proc/%d" % self.pid):
            return None
        pids = []
        for name in os.listdir("/proc"):
            if not name.isdigit():
                continue
            fields = _stat_fields(int(name))
            if fields is not None and int(fields[1]) == self.pid:
                pids.append(int(name))
        return pids

    def zombies(self):
        children = self.children()
        if children is None:
            return None
        return [pid for pid in children if (_stat_fields(pid) or ["Z"])[0] == "Z"]

    def cpu_seconds(self):
        """The CPU time the server used so far (user + system)."""
        fields = _stat_fields(self.pid)
        if fields is None:
            return None
        return (int(fields[11]) + int(fields[12])) / float(os.sysconf("SC_CLK_TCK"))

    def memory_kb(self):
        """The resident memory of the server."""
        try:
            with open("/proc/%d/status" % self.pid) as status:
                for line in status:
                    if line.startswith("VmRSS:"):
                        return int(line.split()[1])
        except OSError:
            pass
        return None


# A test run that is interrupted (Ctrl+C, a closed terminal, `| head`) must not leave its
# servers behind. Two nets: at a normal end of the interpreter every server still running is
# killed; and on Linux the kernel kills a server the moment its test process dies.
_started = []


def _kill_what_is_left():
    for server in _started:
        try:
            if server.is_alive():
                server.process.kill()
        except OSError:
            pass


atexit.register(_kill_what_is_left)


def _die_with_the_tests():
    """Runs in the new process, before the server: asks for SIGKILL when the parent dies."""
    if not IS_LINUX:
        return
    try:
        PR_SET_PDEATHSIG = 1
        ctypes.CDLL(None).prctl(PR_SET_PDEATHSIG, int(signal.SIGKILL))
    except (OSError, AttributeError):
        pass


def _read_text(path):
    try:
        with open(path, "rb") as stream:
            return stream.read().decode("utf-8", "replace")
    except OSError:
        return ""


def _stat_fields(pid):
    """The fields of /proc/<pid>/stat after the command name: state, parent pid, ..."""
    try:
        with open("/proc/%d/stat" % pid) as stat:
            return stat.read().rsplit(")", 1)[1].split()
    except (OSError, IndexError):
        return None


harness_wait_until = wait_until


# --- The base class of the tests ---------------------------------------------------------

class WebservTestCase(unittest.TestCase):
    """One server for all the tests of the class.

    After every test the server must still run and still answer; when the class is done
    it must stop cleanly on SIGINT and leave no child process behind.
    """

    site = None
    server = None
    port = None
    idle_fds = None             # what the server has open with no client: its sockets and logs
    server_options = {}         # passed to Site.start_server()
    check_answers = True        # False: get() and request() do not apply check_invariants()

    @classmethod
    def build_site(cls, site):
        """Hook: add files, scripts and configuration before the server starts."""

    @classmethod
    def setUpClass(cls):
        cls.site = Site()
        try:
            cls.build_site(cls.site)
            cls.server = cls.site.start_server(**cls.server_options)
        except Exception:
            cls.site.remove()
            raise
        cls.port = cls.site.port
        cls.idle_fds = cls.server.settled_fds()

    @classmethod
    def tearDownClass(cls):
        problems = []
        try:
            if not cls.server.is_alive():
                problems.append("the server was not running at the end: " + cls.server.exit_description())
            else:
                zombies = cls.server.zombies()
                if zombies:
                    problems.append("zombie children: %r" % zombies)
                status = cls.server.stop()
                if status != 0:
                    problems.append("after SIGINT: " + cls.server.exit_description())
            if problems:
                problems.append("error log:\n" + cls.server.error_log()[-3000:])
        finally:
            cls.server.kill()
            cls.site.remove()
        if problems:
            raise AssertionError("\n".join(problems))

    def tearDown(self):
        self.assert_server_alive()

    def assert_server_alive(self):
        cls = type(self)
        if not cls.server.is_alive():
            description = cls.server.exit_description()
            log = cls.server.error_log()[-3000:]
            cls.server = cls.site.start_server(**cls.server_options)     # for the next tests
            self.fail("the server died (%s)\n%s" % (description, log))
        try:
            with Connection(cls.port, timeout=5) as connection:
                response = connection.request("GET", "/probe.txt", [("Connection", "close")])
        except (HttpError, OSError) as error:
            self.fail("the server runs but does not answer: %r" % (error,))
        self.assertEqual(response.status, 200, "the server runs but answers the probe with %d" % response.status)

    # Requests on a connection of their own.

    def connect(self, port=None, timeout=5.0):
        connection = Connection(port or self.port, timeout=timeout)
        self.addCleanup(connection.close)
        return connection

    def request(self, method, target, headers=None, body=None, port=None, timeout=5.0, check=None, **options):
        """One request on a new connection; the answer is checked against the invariants."""
        connection = Connection(port or self.port, timeout=timeout)
        try:
            response = connection.request(method, target, headers, body, **options)
        finally:
            connection.close()
        if self.check_answers if check is None else check:
            self.assert_well_formed(response, method)
        return response

    def get(self, target, headers=None, **options):
        return self.request("GET", target, headers, **options)

    def raw(self, data, port=None, timeout=5.0, half_close=False):
        """Sends bytes as they are and returns everything the server sends until it closes."""
        connection = Connection(port or self.port, timeout=timeout)
        try:
            connection.send(data)
            if half_close:
                connection.half_close()
            return connection.read_all()
        finally:
            connection.close()

    def raw_status(self, data, **options):
        """The status code of the first answer to raw bytes, or None when there is no answer."""
        answer = self.raw(data, **options)
        match = re.match(br"^HTTP/1\.1 (\d{3}) ", answer)
        return int(match.group(1)) if match else None

    def assert_nothing_left_open(self, timeout=5.0):
        """The server closed every connection and pipe: it has the descriptors it started with.

        Compared with the idle server, not with a moment before the test: the connection of
        the test before may still have been open then.
        """
        if self.idle_fds is None:
            return                                      # no /proc on this system
        idle = harness_wait_until(lambda: self.server.open_fds() == self.idle_fds, timeout)
        self.assertTrue(idle, "open fds: %r when idle, %r now" % (self.idle_fds, self.server.open_fds()))

    def assert_well_formed(self, response, method="GET"):
        problems = check_invariants(response, method)
        if problems:
            self.fail("answer %d to %s breaks: %s\n%s" % (response.status, method, "; ".join(problems),
                                                          response.head.decode("latin-1")))

    def assert_status(self, response, status):
        self.assertEqual(response.status, status,
                         "expected %d, got %d %s\n%s" % (status, response.status, response.reason,
                                                         response.text()[:300]))
