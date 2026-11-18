"""Connections against the real server: keep-alive and pipelining, slow and vanishing
clients, many connections at once, the file descriptor limit, the timeouts.

    python3 -m unittest discover -s tests/e2e -p test_connections.py -v
    WEBSERV_SLOW=1 python3 -m unittest discover -s tests/e2e -p test_connections.py -v

The second form also runs the tests that wait for the 60 second timeouts (about a minute).
"""
import os
import socket
import threading
import time
import unittest

import harness
from harness import WebservTestCase, build_request

CLIENT_TIMEOUT = 60         # seconds without a byte before the server gives a client up
DRAIN_TIMEOUT = 5           # seconds the rest of a refused request is still read


def fd_limit():
    try:
        import resource
        return resource.getrlimit(resource.RLIMIT_NOFILE)[0]
    except (ImportError, ValueError, OSError):
        return 256


class ConnectionCase(WebservTestCase):
    def open_fds(self):
        return self.server.open_fds()


class KeepAlive(ConnectionCase):
    """One connection, many requests."""

    @classmethod
    def build_site(cls, site):
        site.script("late.py", "import sys, time\ntime.sleep(1)\n"
                               "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nlate')\n")

    def test_thousand_requests_one_after_the_other(self):
        connection = self.connect()
        for index in range(1000):
            response = connection.request("GET", "/probe.txt?n=%d" % index)
            self.assertEqual((response.status, response.body), (200, b"alive\n"), index)
            self.assertEqual(response.header("Connection"), "keep-alive")

    def test_close_is_obeyed(self):
        connection = self.connect()
        response = connection.request("GET", "/probe.txt", [("Connection", "close")])
        self.assertEqual(response.header("Connection"), "close")
        self.assertTrue(connection.wait_closed(3), "the server kept the connection open")

    def test_close_among_other_options(self):
        for value in ("close, TE", "TE, close", "Keep-Alive, Close", "TE,close"):
            connection = self.connect()
            response = connection.request("GET", "/probe.txt", [("Connection", value)])
            self.assertEqual(response.header("Connection"), "close", value)
            self.assertTrue(connection.wait_closed(3), value)

    def test_http_10_closes_unless_asked_to_stay(self):
        connection = self.connect()
        connection.send(b"GET /probe.txt HTTP/1.0\r\n\r\n")
        self.assertEqual(connection.read_response().header("Connection"), "close")
        self.assertTrue(connection.wait_closed(3))

    def test_error_answers_that_keep_the_connection(self):
        connection = self.connect()
        for target, status in (("/nope", 404), ("/docs", 301), ("/old-page", 301), ("/probe.txt", 200)):
            self.assertEqual(connection.request("GET", target).status, status)
        self.assertEqual(connection.request("DELETE", "/probe.txt").status, 405)
        self.assertEqual(connection.request("GET", "/probe.txt").body, b"alive\n")

    def test_error_answers_that_close_the_connection(self):
        # After a request the server could not read, the bytes that follow cannot be trusted.
        for request in (b"BROKEN\r\n\r\n", b"GET / HTTP/1.1\r\n\r\n", b"PUT / HTTP/1.1\r\nHost: x\r\n\r\n",
                        b"GET / HTTP/3.0\r\nHost: x\r\n\r\n"):
            connection = self.connect()
            connection.send(request + build_request("GET", "/probe.txt"))
            first = connection.read_response()
            self.assertEqual(first.header("Connection"), "close", request)
            self.assertTrue(connection.wait_closed(DRAIN_TIMEOUT + 3), request)
            self.assertEqual(connection.buffer, b"", "an answer after the error: %r" % connection.buffer[:60])

    def test_thousand_pipelined_requests(self):
        connection = self.connect(timeout=30)
        connection.send(b"".join(build_request("GET", "/probe.txt?n=%d" % index) for index in range(1000)))
        for index in range(1000):
            response = connection.read_response()
            self.assertEqual((response.status, response.body), (200, b"alive\n"), index)

    def test_pipelined_requests_are_answered_in_order(self):
        # The slow one comes first: the fast ones behind it have to wait for their turn.
        connection = self.connect(timeout=20)
        connection.send(build_request("GET", "/cgi-bin/late.py") + build_request("GET", "/probe.txt")
                        + build_request("HEAD", "/about.html") + build_request("GET", "/nope")
                        + build_request("POST", "/uploads/pipelined.txt", body=b"in a pipeline")
                        + build_request("GET", "/uploads/pipelined.txt")
                        + build_request("DELETE", "/uploads/pipelined.txt"))
        self.assertEqual(connection.read_response().body, b"late")
        self.assertEqual(connection.read_response().body, b"alive\n")
        self.assertEqual(connection.read_response("HEAD").status, 200)
        self.assertEqual(connection.read_response().status, 404)
        self.assertEqual(connection.read_response().status, 201)
        self.assertEqual(connection.read_response().body, b"in a pipeline")
        self.assertEqual(connection.read_response("DELETE").status, 204)

    def test_request_sent_one_byte_at_a_time(self):
        connection = self.connect(timeout=20)
        connection.send_slowly(build_request("POST", "/uploads/slow.txt", [("X-Slow", "yes")], b"byte by byte"))
        self.assertEqual(connection.read_response().status, 201)
        self.assertEqual(self.site.read("www/main/uploads/slow.txt"), b"byte by byte")

    def test_request_that_pauses_everywhere(self):
        request = build_request("GET", "/probe.txt", [("User-Agent", "pauses")])
        connection = self.connect(timeout=20)
        for cut in (3, 4, 15, 28, len(request) - 3, len(request) - 1):
            connection.send(request[:cut])
            time.sleep(0.05)
            connection.send(request[cut:])
            self.assertEqual(connection.read_response().body, b"alive\n", cut)

    def test_idle_connection_is_left_alone(self):
        connection = self.connect()
        connection.request("GET", "/probe.txt")
        self.assertFalse(connection.wait_closed(2), "an idle connection was closed after two seconds")
        self.assertEqual(connection.request("GET", "/probe.txt").body, b"alive\n")

    def test_half_request_is_not_answered_early(self):
        connection = self.connect()
        connection.send(b"GET /probe.txt HTTP/1.1\r\nHost: loc")
        self.assertFalse(connection.wait_closed(2), "half a request was given up after two seconds")
        self.assertEqual(connection.buffer, b"")
        connection.send(b"alhost\r\n\r\n")
        self.assertEqual(connection.read_response().body, b"alive\n")


class BigAnswers(ConnectionCase):
    """Answers that do not fit into one send(): slow readers, readers that leave."""

    SIZE = 24 * 1024 * 1024

    @classmethod
    def build_site(cls, site):
        cls.content = (bytes(bytearray(range(256))) * 4096) * (cls.SIZE // (256 * 4096))
        site.write("www/main/big.bin", cls.content)

    def test_big_file_arrives_whole(self):
        response = self.get("/big.bin", timeout=60)
        self.assertEqual(len(response.body), self.SIZE)
        self.assertTrue(response.body == self.content)

    def test_ten_clients_download_at_once(self):
        results = []

        def fetch():
            try:
                with harness.Connection(self.port, timeout=120) as connection:
                    response = connection.request("GET", "/big.bin")
                results.append(response.status == 200 and response.body == self.content)
            except (harness.HttpError, OSError) as error:
                results.append(repr(error))

        threads = [threading.Thread(target=fetch) for _ in range(10)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(results, [True] * 10)

    def test_slow_reader_does_not_hold_the_others_up(self):
        slow = self.connect(timeout=60)
        slow.send(build_request("GET", "/big.bin"))
        time.sleep(0.3)                                 # the answer is waiting in the server by now
        started = time.time()
        for _ in range(100):
            self.assertEqual(self.get("/probe.txt").body, b"alive\n")
        self.assertLess(time.time() - started, 3)
        response = slow.read_response()                 # now it is read, and nothing is missing
        self.assertTrue(response.body == self.content)

    def test_reader_that_leaves_in_the_middle(self):
        for index in range(12):
            connection = harness.Connection(self.port, timeout=20)
            connection.send(build_request("GET", "/big.bin"))
            connection.sock.recv(65536)                 # the first piece, and no more
            if index % 2:
                connection.reset()
            else:
                connection.close()
        self.assert_nothing_left_open()
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")

    def test_reader_that_never_reads(self):
        silent = [harness.Connection(self.port, timeout=20) for _ in range(5)]
        for connection in silent:
            connection.send(build_request("GET", "/big.bin"))
        time.sleep(0.5)
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")
        for connection in silent:
            connection.close()
        self.assert_nothing_left_open()

    @harness.linux_only
    def test_memory_does_not_grow_with_readers_that_leave(self):
        def leave_early(times):
            for _ in range(times):
                connection = harness.Connection(self.port, timeout=20)
                connection.send(build_request("GET", "/big.bin"))
                connection.sock.recv(65536)
                connection.close()
            time.sleep(0.5)
            return self.server.memory_kb()

        first = leave_early(10)
        second = leave_early(40)
        # Each of them had 24 MB waiting for it: a server that kept them would be 1 GB bigger.
        self.assertLess(second - first, 200 * 1024, "memory grew from %d to %d kB" % (first, second))


class UnreadData(ConnectionCase):
    """The server closes while the client is still sending: its answer must arrive all the same."""

    @classmethod
    def build_site(cls, site):
        site.write("www/main/medium.bin", b"m" * (2 * 1024 * 1024))

    def test_answer_before_a_close_survives_data_that_was_not_read(self):
        # "Connection: close", and more requests behind it that the server will never read.
        # Closing a socket with unread data sends a reset, which can destroy what the
        # client has not read yet.
        for _ in range(20):
            connection = self.connect(timeout=20)
            connection.send(build_request("GET", "/medium.bin", [("Connection", "close")])
                            + build_request("GET", "/probe.txt") * 200)
            response = connection.read_response()
            self.assertEqual(response.status, 200)
            self.assertEqual(len(response.body), 2 * 1024 * 1024)

    def test_413_is_readable_while_the_body_is_still_being_sent(self):
        for _ in range(10):
            connection = self.connect(timeout=20)
            connection.send(b"POST /uploads/huge.bin HTTP/1.1\r\nHost: localhost\r\nContent-Length: 8000000\r\n\r\n")
            try:
                for _ in range(40):
                    connection.send(b"x" * 100000)      # keeps sending the body it announced
            except OSError:
                pass
            response = connection.read_response()
            self.assertEqual(response.status, 413)
            self.assertTrue(response.body.endswith(b"</html>\n"))

    def test_400_is_readable_with_bytes_behind_it(self):
        for _ in range(20):
            connection = self.connect(timeout=20)
            connection.send(b"garbage\r\n\r\n" + b"more garbage that is never read\r\n" * 3000)
            response = connection.read_response()
            self.assertEqual(response.status, 400)
            self.assertTrue(response.body.endswith(b"</html>\n"))


class ManyConnections(ConnectionCase):
    """Hundreds of clients at once."""

    def test_many_idle_connections_then_a_request_on_each(self):
        count = min(400, fd_limit() - 100)
        connections = [harness.Connection(self.port, timeout=30) for _ in range(count)]
        try:
            self.assertEqual(self.get("/probe.txt").body, b"alive\n")       # still answers a newcomer
            for index, connection in enumerate(connections):
                connection.send(build_request("GET", "/probe.txt?n=%d" % index))
            for connection in connections:
                self.assertEqual(connection.read_response().body, b"alive\n")
        finally:
            for connection in connections:
                connection.close()
        self.assert_nothing_left_open()

    def test_clients_that_come_and_go(self):
        for index in range(1500):
            connection = harness.Connection(self.port)
            if index % 3 == 0:
                connection.send(b"GET /probe.txt HTT")                      # leaves in the middle
            if index % 5 == 0:
                connection.reset()
            else:
                connection.close()
        self.assert_nothing_left_open()

    def test_fifty_threads_of_mixed_requests(self):
        failures = []

        def work(number):
            try:
                with harness.Connection(self.port, timeout=60) as connection:
                    for round_number in range(40):
                        name = "t%d_%d.txt" % (number, round_number)
                        body = ("%d-%d" % (number, round_number)).encode() * 50
                        steps = (("POST", "/uploads/" + name, body, 201), ("GET", "/uploads/" + name, None, 200),
                                 ("DELETE", "/uploads/" + name, None, 204), ("GET", "/uploads/" + name, None, 404),
                                 ("GET", "/cgi-bin/hello.py?name=%d" % number, None, 200))
                        for method, target, payload, expected in steps:
                            response = connection.request(method, target, body=payload)
                            if response.status != expected:
                                failures.append("%s %s: %d" % (method, target, response.status))
                            elif method == "GET" and expected == 200 and target.startswith("/uploads") \
                                    and response.body != body:
                                failures.append("%s: another client's bytes" % target)
            except (harness.HttpError, OSError) as error:
                failures.append(repr(error))

        threads = [threading.Thread(target=work, args=(number,)) for number in range(50)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(failures[:5], [])


@harness.not_under_valgrind
class FdLimit(ConnectionCase):
    """A server that runs out of file descriptors keeps serving the clients it has."""

    server_options = {"fd_limit": 40}

    def answers(self, clients, target, timeout=10):
        """Sends one request on each connection and returns the statuses (None: no answer)."""
        for client in clients:
            client.send(build_request("GET", target))
        statuses = []
        for client in clients:
            try:
                statuses.append(client.read_response(timeout=timeout).status)
            except harness.HttpError:
                statuses.append(None)
        return statuses

    @harness.linux_only
    def test_more_clients_than_file_descriptors(self):
        clients = []
        try:
            for _ in range(120):                        # they connect: the kernel queues them
                clients.append(harness.Connection(self.port, timeout=30))
            time.sleep(0.5)
            self.assertLessEqual(len(self.open_fds()), 40)

            # At its limit the server must wait, not spin: accept() would fail again and again.
            cpu = self.server.cpu_seconds()
            time.sleep(1.5)
            self.assertLess(self.server.cpu_seconds() - cpu, 0.5, "the server burns CPU at its fd limit")

            # The clients it did accept are answered. What needs no file is as usual...
            self.assertEqual(self.answers(clients[:20], "/docs"), [301] * 20)
            # ...and a file needs a descriptor of its own, which is not there: an honest 500
            # (nginx answers the same), not a hang and not a crash.
            self.assertTrue(set(self.answers(clients[:20], "/probe.txt")) <= set((200, 500)))

            # As clients leave, the waiting ones get their turn: every one of them is answered.
            statuses = []
            for client in clients:
                statuses += self.answers([client], "/probe.txt")
                client.close()
            self.assertTrue(set(statuses) <= set((200, 500)), set(statuses))
            self.assertIn(200, statuses)
        finally:
            for client in clients:
                client.close()
        self.assert_nothing_left_open()
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")       # and everything is as before

    @harness.linux_only
    def test_script_without_a_descriptor_left_is_an_error_not_a_crash(self):
        clients = [harness.Connection(self.port, timeout=30) for _ in range(120)]
        try:
            time.sleep(0.5)
            for client in clients[:10]:
                client.send(build_request("GET", "/cgi-bin/hello.py"))
            statuses = set()
            for client in clients[:10]:
                try:
                    statuses.add(client.read_response(timeout=10).status)
                except harness.HttpError:
                    statuses.add(None)
            self.assertTrue(statuses <= set((200, 500)), statuses)       # no pipe: 500, never a crash
        finally:
            for client in clients:
                client.close()


class Timeouts(ConnectionCase):
    """The 60 second timeouts. They only run with WEBSERV_SLOW=1, all at the same time."""

    @harness.slow
    def test_the_long_timeouts(self):
        results = {}

        def idle():
            with harness.Connection(self.port, timeout=CLIENT_TIMEOUT + 30) as connection:
                connection.request("GET", "/probe.txt")
                started = time.time()
                closed = connection.wait_closed(CLIENT_TIMEOUT + 20)
                results["idle"] = (closed, time.time() - started, connection.buffer)

        def half_request():
            with harness.Connection(self.port, timeout=CLIENT_TIMEOUT + 30) as connection:
                connection.send(b"GET /probe.txt HTTP/1.1\r\nHost: loc")
                started = time.time()
                try:
                    response = connection.read_response(timeout=CLIENT_TIMEOUT + 20)
                    results["half"] = (response.status, time.time() - started, response.header("Connection"),
                                       connection.wait_closed(5))
                except harness.HttpError as error:
                    results["half"] = (repr(error), time.time() - started, None, None)

        def never_connected_request():
            with harness.Connection(self.port, timeout=CLIENT_TIMEOUT + 30) as connection:
                started = time.time()
                closed = connection.wait_closed(CLIENT_TIMEOUT + 20)
                results["silent"] = (closed, time.time() - started, connection.buffer)

        def drip():
            # A byte every five seconds keeps a request alive: the limit is on silence.
            with harness.Connection(self.port, timeout=CLIENT_TIMEOUT + 30) as connection:
                request = build_request("GET", "/probe.txt", [("X-Drip", "d" * 20)])
                connection.send(request[:-16])
                for offset in range(len(request) - 16, len(request)):
                    time.sleep(5)
                    connection.send(request[offset:offset + 1])
                results["drip"] = connection.read_response().status

        def drain():
            # After a refused request the server ends its side at once and goes on reading
            # ours for a few seconds (a close with unread bytes would be a reset). From here
            # that is only visible in its open file descriptors.
            with harness.Connection(self.port, timeout=30) as connection:
                connection.send(b"POST /uploads/x HTTP/1.1\r\nHost: localhost\r\nContent-Length: 9000000\r\n\r\n")
                response = connection.read_response()
                ended = connection.wait_closed(2)
                open_now = self.server.open_fds()
                started = time.time()
                if open_now is not None:
                    harness.wait_until(lambda: len(self.server.open_fds()) < len(open_now), DRAIN_TIMEOUT + 10)
                results["drain"] = (response.status, ended, time.time() - started, open_now is not None)

        threads = [threading.Thread(target=work) for work in (idle, half_request, never_connected_request, drip, drain)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()

        closed, seconds, extra = results["idle"]
        self.assertTrue(closed, "an idle connection was still open after %d seconds" % seconds)
        self.assertTrue(CLIENT_TIMEOUT - 2 <= seconds <= CLIENT_TIMEOUT + 5, seconds)
        self.assertEqual(extra, b"")                    # closed without a word, like nginx

        status, seconds, connection_header, closed = results["half"]
        self.assertEqual(status, 408)
        self.assertTrue(CLIENT_TIMEOUT - 2 <= seconds <= CLIENT_TIMEOUT + 5, seconds)
        self.assertEqual(connection_header, "close")
        self.assertTrue(closed)

        closed, seconds, extra = results["silent"]
        self.assertTrue(closed)
        self.assertTrue(CLIENT_TIMEOUT - 2 <= seconds <= CLIENT_TIMEOUT + 5, seconds)
        self.assertEqual(extra, b"")

        self.assertEqual(results["drip"], 200)

        status, ended, seconds, measured = results["drain"]
        self.assertEqual(status, 413)
        self.assertTrue(ended, "the server did not end its side after the 413")
        if measured:
            self.assertTrue(DRAIN_TIMEOUT - 2 <= seconds <= DRAIN_TIMEOUT + 3, seconds)


if __name__ == "__main__":
    unittest.main()
