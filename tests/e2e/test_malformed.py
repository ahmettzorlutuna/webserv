"""Requests that are broken, cut off or plain garbage. Whatever arrives, the server has to
stay up, answer with a well-formed error or close the connection, and go on serving.

    python3 -m unittest discover -s tests/e2e -p test_malformed.py -v
"""
import os
import random
import re
import unittest

import harness
from harness import WebservTestCase, build_request, chunked

# What a broken request may be answered with. 500 and the other 5xx are never among them:
# a broken request is the client's fault, not the server's.
CLIENT_ERRORS = (400, 404, 405, 408, 413, 414, 431, 501, 505)
ANSWERS = (200, 201, 204, 301, 302) + CLIENT_ERRORS

STATUS_LINE = re.compile(br"^HTTP/1\.1 (\d{3}) [A-Za-z ]+\r\n")


class BrokenCase(WebservTestCase):
    def answer_to(self, data, half_close=False, timeout=5.0):
        """Everything the server sends for these bytes, until it closes or goes quiet."""
        connection = harness.Connection(self.port, timeout=timeout)
        try:
            try:
                connection.send(data)
            except OSError:
                pass                                    # it closed while we were still sending
            if half_close:
                connection.half_close()
            return connection.read_all()
        finally:
            connection.close()

    def assert_refused(self, data, statuses=(400,), **options):
        """The first answer is one of `statuses`; an error answer closes the connection."""
        answer = self.answer_to(data, **options)
        match = STATUS_LINE.match(answer)
        self.assertIsNotNone(match, "no answer to %r: %r" % (data[:60], answer[:80]))
        self.assertIn(int(match.group(1)), statuses, "%r got %s" % (data[:60], match.group(1)))
        return answer

    def assert_harmless(self, data, **options):
        """Nothing, or answers that start with a status line the server may give."""
        answer = self.answer_to(data, **options)
        if answer:
            match = STATUS_LINE.match(answer)
            self.assertIsNotNone(match, "an answer that is no HTTP: %r -> %r" % (data[:60], answer[:80]))
            self.assertIn(int(match.group(1)), ANSWERS, "%r got %s" % (data[:60], match.group(1)))
        return answer


class Garbage(BrokenCase):
    """Bytes that are no HTTP at all."""

    def test_random_bytes(self):
        generator = random.Random(4242)
        for size in (1, 2, 7, 64, 1000, 5000, 70000):
            data = bytes(bytearray(generator.randrange(256) for _ in range(size)))
            self.assert_harmless(data, half_close=True)

    def test_random_printable_lines(self):
        generator = random.Random(7)
        letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 /:;,.-_?=&%#\t"
        for _ in range(40):
            lines = ["".join(generator.choice(letters) for _ in range(generator.randrange(60)))
                     for _ in range(generator.randrange(1, 8))]
            self.assert_harmless(("\r\n".join(lines) + "\r\n\r\n").encode())

    def test_other_protocols(self):
        tls_hello = b"\x16\x03\x01\x02\x00\x01\x00\x01\xfc\x03\x03" + b"\x8f" * 200
        self.assert_harmless(tls_hello, half_close=True)
        self.assert_refused(b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n", (400, 501, 505))
        self.assert_harmless(b"SSH-2.0-OpenSSH_9.6\r\n", half_close=True)
        self.assert_refused(b"EHLO mail.example.com\r\n\r\n", (400,))

    def test_nothing_but_line_ends(self):
        self.assert_refused(b"\r\n" * 50)
        self.assert_refused(b"\n" * 50)
        self.assertEqual(self.answer_to(b"\r\n\r\n", half_close=True), b"")      # too few to refuse

    def test_nul_bytes(self):
        self.assert_refused(b"\x00" * 100 + b"\r\n\r\n")
        self.assert_refused(b"GET /\x00 HTTP/1.1\r\nHost: x\r\n\r\n")
        self.assert_refused(b"GET / HTTP/1.1\r\nHost: x\x00y\r\n\r\n")
        self.assert_refused(b"G\x00T / HTTP/1.1\r\nHost: x\r\n\r\n")

    def test_bytes_above_127(self):
        self.assert_harmless(b"GET /\xff\xfe\xfd HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        self.assert_harmless("GET /türkçe HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n".encode("utf-8"))
        self.assert_harmless(b"GET / HTTP/1.1\r\nHost: x\r\nX-Bytes: \xc3\x28\xa0\xa1\r\nConnection: close\r\n\r\n")

    def test_connection_without_a_byte(self):
        for _ in range(50):
            harness.Connection(self.port).close()
        connection = self.connect()
        connection.half_close()
        self.assertEqual(connection.read_all(), b"")


class BrokenRequests(BrokenCase):
    """Requests that look like HTTP but break one of its rules."""

    def test_request_lines(self):
        lines = (b"GET", b"GET /", b"GET / HTTP", b"GET / HTTP/", b"/ HTTP/1.1", b"GET HTTP/1.1", b"GET  HTTP/1.1",
                 b"GET / / HTTP/1.1", b"GET /a b HTTP/1.1", b"HTTP/1.1 200 OK", b"GET / HTTP/1.1\x0b",
                 b"\x7fGET / HTTP/1.1", b"GET /\x01 HTTP/1.1", b"GET /\r HTTP/1.1")
        for line in lines:
            self.assert_refused(line + b"\r\nHost: x\r\n\r\n", (400,))

    def test_carriage_return_without_line_feed(self):
        self.assert_harmless(b"GET / HTTP/1.1\rHost: x\r\r", half_close=True)
        self.assert_refused(b"GET / HTTP/1.1\r\nHost: x\rX: y\r\n\r\n")

    def test_both_a_length_and_a_coding(self):
        request = (b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n"
                   b"0\r\n\r\n")
        self.assert_refused(request)

    def test_codings_the_server_does_not_know(self):
        for coding in (b"gzip", b"gzip, chunked", b"chunked, chunked", b"identity", b"x"):
            self.assert_refused(b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: " + coding
                                + b"\r\n\r\n0\r\n\r\n", (501,))

    def test_chunk_sizes_that_are_no_sizes(self):
        head = b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        for size_line in (b"zz", b"-1", b"", b"5 5", b"0x5", b"+5", b"5.0", b"g", b"\x00", b";x", b"5h"):
            self.assert_refused(head + size_line + b"\r\nhello\r\n0\r\n\r\n")

    def test_chunk_sizes_that_are_read_generously(self):
        # Blanks around the size, leading zeros and an extension do not change the size.
        for index, size_line in enumerate((b"5 ", b" 5", b"5\t", b"005", b"5;name=value", b"5 ; x")):
            target = ("/uploads/generous%d.txt" % index).encode()
            answer = self.answer_to(b"POST " + target + b" HTTP/1.1\r\nHost: x\r\nConnection: close\r\n"
                                    b"Transfer-Encoding: chunked\r\n\r\n" + size_line + b"\r\nhello\r\n0\r\n\r\n")
            self.assertTrue(answer.startswith(b"HTTP/1.1 201 Created\r\n"), "%r: %r" % (size_line, answer[:40]))
            self.assertEqual(self.site.read("www/main/uploads/generous%d.txt" % index), b"hello")

    def test_chunk_size_that_does_not_fit_a_number(self):
        head = b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        self.assert_refused(head + b"f" * 17 + b"\r\n", (400, 413))
        self.assert_refused(head + b"1" + b"0" * 40 + b"\r\n", (400, 413))

    def test_chunk_size_line_that_never_ends(self):
        head = b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        self.assert_refused(head + b"5;" + b"e" * 5000)

    def test_chunk_data_without_its_line_end(self):
        head = b"POST /uploads/x HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        self.assert_refused(head + b"5\r\nhelloXX0\r\n\r\n")
        self.assert_refused(head + b"5\r\nhello\n0\r\n\r\n")

    def test_bytes_after_the_body_are_the_next_request(self):
        # Three bytes more than the length says: they are read as a request, which they are not.
        answer = self.answer_to(build_request("POST", "/uploads/extra.txt", body=b"12345") + b"678\r\n\r\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 201 Created\r\n"), answer[:60])
        self.assertIn(b"HTTP/1.1 400 Bad Request\r\n", answer)
        self.assertEqual(self.site.read("www/main/uploads/extra.txt"), b"12345")

    def test_broken_request_after_a_good_one(self):
        answer = self.answer_to(build_request("GET", "/probe.txt") + b"this is no request\r\n\r\n"
                                + build_request("GET", "/probe.txt"))
        self.assertEqual(answer.count(b"HTTP/1.1 200 OK\r\n"), 1)       # the one before the error
        self.assertEqual(answer.count(b"HTTP/1.1 400 Bad Request\r\n"), 1)
        self.assertTrue(answer.rstrip().endswith(b"</html>"))           # nothing after the error


class CutOffRequests(BrokenCase):
    """A client that stops in the middle: at every byte of a request, with and without a goodbye."""

    def test_every_prefix_of_a_get(self):
        request = build_request("GET", "/probe.txt?x=1", [("User-Agent", "cut"), ("Accept", "*/*")])
        for length in range(len(request)):
            answer = self.answer_to(request[:length], half_close=True)
            self.assertEqual(answer, b"", "an answer to a request cut after %d bytes: %r" % (length, answer[:60]))

    def test_every_prefix_of_a_post(self):
        request = build_request("POST", "/uploads/cut.txt", [("Content-Type", "text/plain")], b"0123456789")
        for length in range(len(request)):
            self.assertEqual(self.answer_to(request[:length], half_close=True), b"")
        self.assertFalse(any(name.startswith("cut") for name in self.uploads()))

    def test_every_prefix_of_a_chunked_post(self):
        request = build_request("POST", "/uploads/cut-chunked.txt", [("Transfer-Encoding", "chunked")],
                                chunked(b"hello chunked world", [5], trailers=b"X-T: 1\r\n"))
        for length in range(len(request)):
            self.assertEqual(self.answer_to(request[:length], half_close=True), b"")
        self.assertFalse(any(name.startswith("cut") for name in self.uploads()))

    def test_reset_at_every_fifth_byte(self):
        request = build_request("POST", "/cgi-bin/form.py", [("Content-Type", "text/plain")], b"a=1&b=2")
        for length in range(0, len(request) + 1, 5):
            connection = harness.Connection(self.port)
            connection.send(request[:length])
            connection.reset()

    def test_complete_request_then_gone_before_the_answer(self):
        for target in ("/probe.txt", "/cgi-bin/hello.py", "/nope", "/docs"):
            for _ in range(10):
                connection = harness.Connection(self.port)
                connection.send(build_request("GET", target))
                connection.reset()
        if self.server.children() is not None:
            self.assertTrue(harness.wait_until(lambda: not self.server.children(), 5),
                            "scripts of clients that left are still running")

    def uploads(self):
        return os.listdir(self.site.path("www/main/uploads"))


class Mutations(BrokenCase):
    """Valid requests with a few bytes changed: many small accidents, the same ones on every run."""

    SEEDS = (
        build_request("GET", "/probe.txt?a=1&b=2", [("User-Agent", "mutant/1.0"), ("Accept", "*/*")]),
        build_request("HEAD", "/docs/", [("Connection", "keep-alive")]),
        build_request("POST", "/uploads/mutant.txt", [("Content-Type", "text/plain")], b"twenty bytes of body"),
        build_request("POST", "/uploads/mutant.bin", [("Transfer-Encoding", "chunked")],
                      chunked(b"a chunked body, in pieces of seven bytes", [7])),
        build_request("POST", "/cgi-bin/form.py", [("Content-Type", "application/x-www-form-urlencoded")],
                      b"name=mutant&message=hello"),
        build_request("DELETE", "/uploads/nothing.txt"),
        build_request("GET", "/cgi-bin/hello.py?name=mutant"),
        build_request("GET", "/", [("Host", "example.com")], version="HTTP/1.0"),
    )
    PIECES = (b"\r\n", b"\n", b"\r", b" ", b":", b"/", b"..", b"%", b"%00", b"\x00", b"\xff", b"HTTP/1.1", b"chunked",
              b"Content-Length: 5\r\n", b"Transfer-Encoding: chunked\r\n", b"0\r\n\r\n", b"A" * 300, b"?", b"#", b"\t")

    def mutate(self, generator, data):
        data = bytearray(data)
        for _ in range(generator.randrange(1, 4)):
            choice = generator.randrange(6)
            position = generator.randrange(len(data) + 1)
            if choice == 0 and data:                                        # change a byte
                data[position % len(data)] = generator.randrange(256)
            elif choice == 1 and data:                                      # remove some bytes
                del data[position % len(data):position % len(data) + generator.randrange(1, 12)]
            elif choice == 2:                                               # insert a piece
                data[position:position] = generator.choice(self.PIECES)
            elif choice == 3 and data:                                      # repeat a part
                start = position % len(data)
                data[start:start] = data[start:start + generator.randrange(1, 40)]
            elif choice == 4:                                               # cut the end off
                del data[position:]
            else:                                                           # swap two halves
                data = data[position:] + data[:position]
        return bytes(data)

    def test_mutated_requests(self):
        generator = random.Random(20261118)
        for round_number in range(400):
            seed = self.SEEDS[round_number % len(self.SEEDS)]
            data = self.mutate(generator, seed)
            # Most rounds end with a goodbye. Every eighth one leaves the server waiting, as a
            # client that hangs would, and goes away without a word a moment later.
            if round_number % 8 == 7:
                self.assert_harmless(data, timeout=0.1)
            else:
                self.assert_harmless(data, half_close=True)
        if self.server.children() is not None:
            self.assertTrue(harness.wait_until(lambda: not self.server.children(), 15),
                            "scripts of mutated requests are still running")
        # None of them was the server's fault.
        errors = [line for line in self.server.access_log().splitlines() if re.search(r'" 5(00|02|03|04) ', line)]
        self.assertEqual(errors, [], "broken requests were answered with a 5xx")


if __name__ == "__main__":
    unittest.main()
