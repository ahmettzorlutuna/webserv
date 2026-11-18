#!/usr/bin/env python3
"""Makes the memory of the server run out at every single allocation of a request, and
checks that it never dies, never hangs and always recovers.

    tests/tools/run_oom_sweep.sh            (builds the special server and runs this script)

The server is linked with tests/tools/oom_new.cpp: its operator new can be told to fail.
For every scenario (a file, an error page, a listing, an upload, a script, ...) the script
first counts the allocations K the scenario needs. Then, for every N from 1 to K:

  - only allocation N fails;
  - every allocation from N on fails, until the scenario is over.

After each of these the memory is "back", and the server has to be alive and answer a
plain request correctly. The scenario itself may get any answer, or none.
"""
import mmap
import os
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "e2e"))
import harness                                                          # noqa: E402
from harness import build_request, chunked, multipart                   # noqa: E402

LONG = struct.calcsize("l")


class Control(object):
    """The three numbers shared with the server (see oom_new.cpp)."""

    def __init__(self):
        handle, self.path = tempfile.mkstemp(prefix="webserv_oom_")
        os.write(handle, b"\0" * (3 * LONG))
        self.memory = mmap.mmap(handle, 3 * LONG)
        os.close(handle)

    def set(self, count=0, fail_once=0, fail_from=0):
        struct.pack_into("lll", self.memory, 0, count, fail_once, fail_from)

    def count(self):
        return struct.unpack_from("l", self.memory, 0)[0]

    def remove(self):
        self.memory.close()
        os.remove(self.path)


def send(port, data, wait=1.0, half_close=False):
    """Sends bytes and reads until the server closes or is quiet; whatever happens is fine."""
    try:
        connection = harness.Connection(port, timeout=wait)
    except OSError:
        return b""
    try:
        connection.send(data)
        if half_close:
            connection.half_close()
        return connection.read_all()
    except (harness.HttpError, OSError):
        return b""
    finally:
        connection.close()


def closing(method, target, headers=None, body=None):
    return build_request(method, target, list(headers or []) + [("Connection", "close")], body)


FORM, FORM_TYPE = multipart([("title", None, b"a field", None), ("file", "form.txt", b"form data", "text/plain")])

SCENARIOS = (
    ("a file", lambda port: send(port, closing("GET", "/about.html"))),
    ("a HEAD", lambda port: send(port, closing("HEAD", "/about.html"))),
    ("a missing file, custom error page", lambda port: send(port, closing("GET", "/nope"))),
    ("a redirect to a directory", lambda port: send(port, closing("GET", "/docs"))),
    ("a directory listing", lambda port: send(port, closing("GET", "/listing/"))),
    ("a method that is not allowed", lambda port: send(port, closing("DELETE", "/"))),
    ("a virtual host", lambda port: send(port, closing("GET", "/", [("Host", "example.com")]))),
    ("an upload", lambda port: send(port, closing("POST", "/uploads/oom.txt", body=b"x" * 3000))),
    ("a chunked upload", lambda port: send(port, closing("POST", "/uploads/oom.txt",
                                                         [("Transfer-Encoding", "chunked")],
                                                         chunked(b"y" * 3000, [700])))),
    ("a form upload", lambda port: send(port, closing("POST", "/uploads", [("Content-Type", FORM_TYPE)], FORM))),
    ("a DELETE", lambda port: send(port, closing("DELETE", "/uploads/victim.txt"))),
    ("a body over the limit", lambda port: send(port, b"POST /uploads/x HTTP/1.1\r\nHost: localhost\r\n"
                                                      b"Content-Length: 99999999\r\n\r\n", half_close=True)),
    ("a broken request", lambda port: send(port, b"this is no request\r\n\r\n")),
    ("an unknown method", lambda port: send(port, b"PATCH / HTTP/1.1\r\nHost: x\r\n\r\n")),
    ("three pipelined requests", lambda port: send(port, build_request("GET", "/probe.txt")
                                                   + build_request("GET", "/nope")
                                                   + closing("GET", "/about.html"))),
    ("a request cut in the middle", lambda port: send(port, b"GET /about.html HTTP/1.1\r\nHost: loc", half_close=True)),
    ("a script", lambda port: send(port, closing("GET", "/cgi-bin/hello.py?name=oom"), wait=5)),
    ("a script with a body", lambda port: send(port, closing("POST", "/cgi-bin/form.py", body=b"a=1&b=2"), wait=5)),
    ("a script that fails", lambda port: send(port, closing("GET", "/cgi-bin/error.py"), wait=5)),
    ("a script that does not exist", lambda port: send(port, closing("GET", "/cgi-bin/nope.py"), wait=5)),
)


class Sweep(object):
    def __init__(self):
        self.control = Control()
        self.site = harness.Site()
        self.site.write("www/main/errors/50x.html", "custom 50x page\n")
        self.server = self.site.start_server(environment=dict(os.environ, OOM_CONTROL=self.control.path))
        self.port = self.site.port
        self.idle_fds = self.server.settled_fds()
        self.problems = []
        self.trials = 0

    def prepare(self):
        """What a scenario may have used up: the file DELETE removes, the uploads."""
        store = self.site.path("www/main/uploads")
        for name in os.listdir(store):
            if name != ".keep":
                os.remove(os.path.join(store, name))
        self.site.write("www/main/uploads/victim.txt", "to be deleted")

    def recovered(self, what):
        """The memory is back: the server has to be alive and answer a plain request."""
        self.control.set()
        self.trials += 1
        if not self.server.is_alive():
            self.problems.append("DEAD     %s: %s\n%s" % (what, self.server.exit_description(),
                                                         self.server.error_log()[-600:]))
            self.server = self.site.start_server(environment=dict(os.environ, OOM_CONTROL=self.control.path))
            return False
        for attempt in range(3):
            answer = send(self.port, closing("GET", "/probe.txt"), wait=3)
            if answer.startswith(b"HTTP/1.1 200 OK\r\n") and answer.endswith(b"\r\n\r\nalive\n"):
                return True
        if not answer:
            self.problems.append("HANG     %s: no answer to a plain request afterwards" % what)
        else:
            self.problems.append("CORRUPT  %s: a plain request got %r" % (what, answer[:120]))
        return False

    def nothing_left(self, what):
        """No script and no connection of the trials is left behind."""
        gone = harness.wait_until(lambda: not self.server.children(), 12)
        if not gone:
            self.problems.append("LEAK     %s: children left: %r" % (what, self.server.children()))
        idle = harness.wait_until(lambda: self.server.open_fds() == self.idle_fds, 8)
        if not idle:
            self.problems.append("LEAK     %s: open fds %r, idle %r" % (what, self.server.open_fds(), self.idle_fds))

    def run(self, name, scenario):
        self.prepare()
        self.control.set()
        scenario(self.port)
        needed = self.control.count()
        failed_before = len(self.problems)
        for number in range(1, needed + 1):
            for mode in ("once", "from"):
                self.prepare()
                if mode == "once":
                    self.control.set(fail_once=number)
                else:
                    self.control.set(fail_from=number)
                scenario(self.port)
                self.recovered("%s, allocation %d of %d (%s)" % (name, number, needed, mode))
        self.nothing_left(name)
        verdict = "ok" if len(self.problems) == failed_before else "%d PROBLEM(S)" % (len(self.problems) - failed_before)
        print("%-36s %4d allocations, %4d trials: %s" % (name, needed, 2 * needed, verdict))
        sys.stdout.flush()

    def close(self):
        status = None
        if self.server.is_alive():
            self.control.set()
            status = self.server.stop()
        self.server.kill()
        self.site.remove()
        self.control.remove()
        return status


def main():
    only = sys.argv[1:]
    sweep = Sweep()
    started = time.time()
    try:
        for name, scenario in SCENARIOS:
            if not only or any(word in name for word in only):
                sweep.run(name, scenario)
    finally:
        status = sweep.close()
    print()
    for problem in sweep.problems[:20]:
        print(problem)
    if len(sweep.problems) > 20:
        print("... and %d more" % (len(sweep.problems) - 20))
    if status not in (0, None):
        sweep.problems.append("exit status %r at the end" % status)
        print("the server stopped with status %r" % status)
    print("%d trials in %.0f seconds" % (sweep.trials, time.time() - started))
    if sweep.problems:
        print("== %d problem(s): the server does not survive running out of memory everywhere" % len(sweep.problems))
        return 1
    print("== the server survived every allocation failure and always recovered")
    return 0


if __name__ == "__main__":
    sys.exit(main())
