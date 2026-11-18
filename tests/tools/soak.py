#!/usr/bin/env python3
"""A long mixed load on the real server: files, uploads, deletes, scripts, errors, broken
requests and clients that leave, all at the same time. While it runs, the memory, the open
descriptors and the child processes of the server are sampled.

    python3 tests/tools/soak.py              one minute, 24 clients
    python3 tests/tools/soak.py 600          ten minutes
    python3 tests/tools/soak.py 600 48       ten minutes, 48 clients

At the end the server has to be as it was before: memory that stopped growing, the
descriptors of an idle server, no child process, no CPU used while idle, and not one
unexpected answer on the way.
"""
import os
import random
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "e2e"))
import harness                                                          # noqa: E402
from harness import build_request, chunked, multipart                   # noqa: E402

ECHO = """\
import sys
data = sys.stdin.buffer.read()
sys.stdout.buffer.write(b"Content-Type: application/octet-stream\\r\\n\\r\\n" + data)
"""


class Load(object):
    def __init__(self, seconds, clients):
        self.seconds = seconds
        self.clients = clients
        self.site = harness.Site()
        self.site.script("echo.py", ECHO)
        self.site.write("www/main/medium.bin", os.urandom(1024 * 1024))
        self.medium = self.site.read("www/main/medium.bin")
        self.server = self.site.start_server()
        self.port = self.site.port
        self.idle_fds = self.server.settled_fds()
        self.lock = threading.Lock()
        self.done = {}                  # kind of request -> how many
        self.unexpected = []
        self.stop_at = 0

    def count(self, kind):
        with self.lock:
            self.done[kind] = self.done.get(kind, 0) + 1

    def wrong(self, kind, detail):
        with self.lock:
            if len(self.unexpected) < 50:
                self.unexpected.append("%s: %s" % (kind, detail))

    def expect(self, kind, response, status, body=None):
        problems = harness.check_invariants(response, "HEAD" if kind == "head" else "GET")
        if response.status != status:
            self.wrong(kind, "status %d instead of %d" % (response.status, status))
        elif body is not None and response.body != body:
            self.wrong(kind, "another body (%d bytes instead of %d)" % (len(response.body), len(body)))
        elif problems:
            self.wrong(kind, "; ".join(problems))
        self.count(kind)

    # --- what one client does, again and again ---------------------------------------

    def client(self, number):
        generator = random.Random(1000 + number)
        connection = None
        while time.time() < self.stop_at:
            kind = generator.choice(("file", "file", "big file", "head", "missing", "redirect", "upload",
                                     "chunked upload", "form", "script", "script", "script with a body",
                                     "not allowed", "broken", "leaves", "byte by byte"))
            try:
                if connection is None:
                    connection = harness.Connection(self.port, timeout=30)
                if kind in ("broken", "leaves", "byte by byte"):
                    self.own_connection(kind, generator, number)
                else:
                    self.on_keep_alive(kind, connection, generator, number)
            except (harness.HttpError, OSError) as error:
                self.wrong(kind, repr(error))
                if connection is not None:
                    connection.close()
                connection = None
            if connection is not None and generator.randrange(20) == 0:
                connection.close()                      # now and then a new connection
                connection = None
        if connection is not None:
            connection.close()

    def on_keep_alive(self, kind, connection, generator, number):
        if kind == "file":
            self.expect(kind, connection.request("GET", "/probe.txt"), 200, b"alive\n")
        elif kind == "big file":
            self.expect(kind, connection.request("GET", "/medium.bin"), 200, self.medium)
        elif kind == "head":
            self.expect(kind, connection.request("HEAD", "/about.html"), 200)
        elif kind == "missing":
            self.expect(kind, connection.request("GET", "/nope-%d" % generator.randrange(1000)), 404)
        elif kind == "redirect":
            self.expect(kind, connection.request("GET", "/docs"), 301)
        elif kind == "not allowed":
            self.expect(kind, connection.request("DELETE", "/probe.txt"), 405)
        elif kind == "script":
            self.expect(kind, connection.request("GET", "/cgi-bin/hello.py?name=soak"), 200)
        elif kind == "script with a body":
            body = os.urandom(generator.randrange(1, 100000))
            self.expect(kind, connection.request("POST", "/cgi-bin/echo.py", body=body), 200, body)
        elif kind in ("upload", "chunked upload"):
            body = os.urandom(generator.randrange(0, 200000))
            name = "soak_%d_%d.bin" % (number, generator.randrange(10 ** 9))
            if kind == "upload":
                created = connection.request("POST", "/uploads/" + name, body=body)
            else:
                created = connection.request("POST", "/uploads/" + name, [("Transfer-Encoding", "chunked")],
                                             chunked(body, [generator.randrange(1, 9000)]))
            self.expect(kind, created, 201)
            self.expect("download", connection.request("GET", "/uploads/" + name), 200, body)
            deleted = connection.request("DELETE", "/uploads/" + name)
            if deleted.status != 204:
                self.wrong("delete", "status %d" % deleted.status)
            self.count("delete")
        elif kind == "form":
            name = "form_%d_%d.txt" % (number, generator.randrange(10 ** 9))
            body, content_type = multipart([("note", None, b"x", None), ("file", name, b"form " * 500, None)])
            self.expect(kind, connection.request("POST", "/uploads", [("Content-Type", content_type)], body), 201)
            connection.request("DELETE", "/uploads/" + name)

    def own_connection(self, kind, generator, number):
        connection = harness.Connection(self.port, timeout=30)
        try:
            if kind == "broken":
                connection.send(os.urandom(generator.randrange(1, 300)) + b"\r\n\r\n")
                connection.read_all(timeout=1)          # a 400, or nothing: both are fine
            elif kind == "leaves":
                request = build_request("POST", "/cgi-bin/echo.py", body=b"x" * 50000)
                connection.send(request[:generator.randrange(1, len(request))])
                if generator.randrange(2):
                    connection.reset()
            else:
                connection.send_slowly(build_request("GET", "/probe.txt", [("Connection", "close")]))
                response = connection.read_response()
                if response.status != 200:
                    self.wrong(kind, "status %d" % response.status)
            self.count(kind)
        finally:
            connection.close()

    # --- the run -----------------------------------------------------------------------

    def run(self):
        started = time.time()
        self.stop_at = started + self.seconds
        threads = [threading.Thread(target=self.client, args=(number,)) for number in range(self.clients)]
        for thread in threads:
            thread.start()
        samples = []
        while time.time() < self.stop_at:
            time.sleep(min(5, max(0.5, self.seconds / 12.0)))
            samples.append((time.time() - started, self.server.memory_kb(), len(self.server.open_fds() or []),
                            len(self.server.children() or [])))
            print("%5.0f s  %7d kB  %4d open fds  %3d children  %8d requests"
                  % (samples[-1] + (sum(self.done.values()),)))
            sys.stdout.flush()
        for thread in threads:
            thread.join()
        return samples

    def verdict(self, samples):
        problems = list(self.unexpected)
        if not self.server.is_alive():
            return ["the server died: " + self.server.exit_description() + "\n" + self.server.error_log()[-800:]]
        if not harness.wait_until(lambda: not self.server.children(), 15):
            problems.append("children left: %r" % self.server.children())
        if not harness.wait_until(lambda: self.server.open_fds() == self.idle_fds, 10):
            problems.append("open fds %r, idle %r" % (self.server.open_fds(), self.idle_fds))
        # The memory has to level off: the second half of the run must not sit far above the first.
        half = len(samples) // 2
        if half >= 2:
            first = max(sample[1] for sample in samples[:half])
            second = max(sample[1] for sample in samples[half:])
            print("memory at its highest: %d kB in the first half, %d kB in the second" % (first, second))
            if second > first * 1.5 + 30000:
                problems.append("memory keeps growing: %d kB, then %d kB" % (first, second))
        cpu = self.server.cpu_seconds()
        time.sleep(2)
        used = self.server.cpu_seconds() - cpu
        print("idle afterwards: %d kB, %.3f s of CPU in 2 s" % (self.server.memory_kb(), used))
        if used > 0.1:
            problems.append("the idle server used %.2f s of CPU in 2 s" % used)
        errors = [line for line in self.server.access_log().splitlines() if '" 500 ' in line or '" 502 ' in line
                  or '" 504 ' in line]
        if errors:
            problems.append("%d answers were a 5xx, e.g. %s" % (len(errors), errors[0]))
        return problems


def main():
    seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 60
    clients = int(sys.argv[2]) if len(sys.argv) > 2 else 24
    load = Load(seconds, clients)
    try:
        samples = load.run()
        problems = load.verdict(samples)
        status = load.server.stop() if load.server.is_alive() else None
    finally:
        load.server.kill()
        load.site.remove()
    print()
    for kind in sorted(load.done):
        print("%8d  %s" % (load.done[kind], kind))
    print("%8d  requests in %d seconds with %d clients" % (sum(load.done.values()), seconds, clients))
    if status != 0:
        problems.append("the server stopped with status %r" % status)
    for problem in problems[:20]:
        print("PROBLEM  " + problem)
    if problems:
        print("== %d problem(s)" % len(problems))
        return 1
    print("== the server came through the load unchanged")
    return 0


if __name__ == "__main__":
    sys.exit(main())
