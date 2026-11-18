"""Starting and stopping the server: its arguments, configurations it must refuse, ports
that are taken, signals. Whatever it is given, it must end with a clear message and a
normal exit status, never with a crash.

    python3 -m unittest discover -s tests/e2e -p test_startup.py -v
"""
import glob
import os
import random
import signal
import socket
import subprocess
import time
import unittest

import harness
from harness import Connection, Server, Site, patient


def run_binary(arguments, directory, timeout=10.0, memory_limit=None):
    """Runs the server until it exits by itself: (exit status, stdout, stderr).

    The status is None when it was still running after `timeout` seconds (it is killed then).
    """
    def before_exec():
        if memory_limit is not None:
            import resource
            resource.setrlimit(resource.RLIMIT_AS, (memory_limit, memory_limit))

    process = subprocess.Popen([harness.BINARY] + arguments, cwd=directory, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               preexec_fn=before_exec if memory_limit is not None else None)
    try:
        out, err = process.communicate(timeout=patient(timeout))
        status = process.returncode
    except subprocess.TimeoutExpired:
        process.kill()
        out, err = process.communicate()
        status = None
    return status, out.decode("utf-8", "replace"), err.decode("utf-8", "replace")


class RefusedConfigurations(unittest.TestCase):
    """A configuration that cannot be used ends the server at once: status 1 and one [emerg] line."""

    @classmethod
    def setUpClass(cls):
        cls.site = Site()

    @classmethod
    def tearDownClass(cls):
        cls.site.remove()

    def assert_refused(self, arguments, directory=None, expected=None, **options):
        status, out, err = run_binary(arguments, directory or self.site.root, **options)
        self.assertIsNotNone(status, "still running: it should have refused %r" % (arguments,))
        self.assertEqual(status, 1, "exit status %r for %r\n%s" % (status, arguments, err))
        self.assertEqual(out, "")
        self.assertIn("[emerg]", err)
        self.assertEqual(len(err.strip().splitlines()), 1, "more than one line:\n" + err)
        if expected is not None:
            self.assertIn(expected, err)
        return err

    def refuse_text(self, text, **options):
        if not isinstance(text, bytes):
            text = text.encode("utf-8")
        return self.assert_refused([self.site.write("refused.conf", text)], **options)

    def test_bad_configuration_files_of_the_repository(self):
        files = sorted(glob.glob(os.path.join(harness.REPO_ROOT, "config", "bad", "*.conf")))
        self.assertGreaterEqual(len(files), 20)
        for path in files:
            with open(path) as stream:
                first_line = stream.readline().strip()
            self.assertTrue(first_line.startswith("# Expected: "), path)
            # The messages name the file the way it was given: relative to the repository.
            relative = os.path.relpath(path, harness.REPO_ROOT)
            with self.subTest(relative):
                self.assert_refused([relative], harness.REPO_ROOT, expected=first_line[len("# Expected: "):])

    def test_file_that_does_not_exist(self):
        self.assert_refused([self.site.path("no_such_file.conf")], expected="no_such_file.conf")

    def test_directory_instead_of_a_file(self):
        self.assert_refused([self.site.path("www")])

    @unittest.skipIf(os.geteuid() == 0, "root reads everything")
    def test_file_without_read_permission(self):
        path = self.site.write("secret.conf", "server { listen 8080; }\n", mode=0)
        self.assert_refused([path], expected="secret.conf")

    def test_empty_file(self):
        self.refuse_text("")

    def test_only_comments_and_blank_lines(self):
        self.refuse_text("# nothing here\n\n   \n\t\n# still nothing\n")

    def test_random_bytes(self):
        generator = random.Random(42)
        for size in (1, 10, 1000, 100000):
            with self.subTest(size=size):
                self.refuse_text(bytes(bytearray(generator.randrange(256) for _ in range(size))))

    def test_nul_bytes(self):
        self.refuse_text(b"server {\0 listen 8080; }\n")
        self.refuse_text(b"\0" * 5000)

    def test_very_long_word(self):
        self.refuse_text("server { listen " + "9" * 1000000 + "; }\n")
        self.refuse_text("x" * 5000000)

    def test_thousands_of_open_braces(self):
        # A parser that calls itself for every `{` would run out of stack here.
        self.refuse_text("server { location / " + "{ " * 100000)
        self.refuse_text("server {\n" * 100000)
        self.refuse_text("{" * 1000000)
        self.refuse_text("}" * 1000000)

    def test_thousands_of_directives(self):
        self.refuse_text("server {\n" + "    bogus_directive on;\n" * 200000 + "}\n")

    def test_missing_end(self):
        valid = self.site.render(harness.DEFAULT_CONFIG)
        for cut in (1, len(valid) // 4, len(valid) // 2, len(valid) - 3):
            with self.subTest(cut=cut):
                self.refuse_text(valid[:cut])

    def test_endless_file(self):
        # /dev/zero never ends: the server must give up, not fill the memory of the machine.
        if not os.path.exists("/dev/zero"):
            self.skipTest("no /dev/zero")
        status, out, err = run_binary(["/dev/zero"], self.site.root, timeout=20,
                                      memory_limit=1024 * 1024 * 1024)
        self.assertEqual(status, 1, "status %r\n%s" % (status, err[-500:]))
        self.assertIn("[emerg]", err)

    def test_too_many_arguments(self):
        status, out, err = run_binary([self.site.config_path(), "another"], self.site.root)
        self.assertEqual(status, 1)
        self.assertIn("Usage", err)

    def test_default_configuration_is_missing(self):
        # Without an argument the default path is used; here there is no such file.
        self.assert_refused([], expected="config/default.conf")

    def test_address_that_is_not_ours(self):
        port = harness.free_port()
        err = self.refuse_text("server { listen 192.0.2.1:%d; root /tmp; }\n" % port)
        self.assertIn("bind()", err)

    def test_host_that_does_not_exist(self):
        self.refuse_text("server { listen no-such-host.invalid:8080; root /tmp; }\n", timeout=30)

    def test_privileged_port(self):
        if os.geteuid() == 0:
            self.skipTest("root may bind any port")
        try:
            with open("/proc/sys/net/ipv4/ip_unprivileged_port_start") as stream:
                if int(stream.read()) <= 80:
                    self.skipTest("port 80 is not privileged on this system")
        except (OSError, ValueError):
            pass
        err = self.refuse_text("server { listen 127.0.0.1:80; root /tmp; }\n")
        self.assertIn("bind()", err)


class Ports(unittest.TestCase):
    def setUp(self):
        self.site = Site()
        self.addCleanup(self.site.remove)

    def start(self, site):
        server = site.start_server()
        self.addCleanup(server.kill)
        return server

    def test_second_server_on_the_same_port_is_refused(self):
        first = self.start(self.site)
        status, out, err = run_binary([self.site.config_path()], self.site.root)
        self.assertEqual(status, 1, err)
        self.assertIn("[emerg]", err)
        self.assertIn("bind()", err)
        # The first one is not disturbed.
        with Connection(self.site.port) as connection:
            self.assertEqual(connection.request("GET", "/").status, 200)
        self.assertEqual(first.stop(), 0)

    def test_port_taken_by_another_program(self):
        blocker = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.addCleanup(blocker.close)
        blocker.bind((harness.HOST, self.site.port))
        blocker.listen(1)
        status, out, err = run_binary([self.site.config_path()], self.site.root)
        self.assertEqual(status, 1, err)
        self.assertIn("bind()", err)

    def test_port_is_free_again_right_after_a_stop(self):
        # SO_REUSEADDR: connections of the old server in TIME_WAIT do not block the new one.
        for _ in range(3):
            server = self.start(self.site)
            with Connection(self.site.port) as connection:
                self.assertEqual(connection.request("GET", "/").status, 200)
            self.assertEqual(server.stop(), 0)

    def test_two_sites_on_two_ports(self):
        self.start(self.site)
        with Connection(self.site.port) as connection:
            self.assertIn("main site", connection.request("GET", "/").text())
        with Connection(self.site.second_port) as connection:
            self.assertIn("second site", connection.request("GET", "/").text())

    def test_listens_only_on_the_configured_address(self):
        # The configuration says 127.0.0.1: another local address must not answer.
        self.start(self.site)
        with self.assertRaises(OSError):
            socket.create_connection(("127.0.0.2", self.site.port), timeout=1).close()


class Signals(unittest.TestCase):
    def setUp(self):
        self.site = Site()
        self.addCleanup(self.site.remove)
        self.site.script("sleep.py", "import time\ntime.sleep(60)\n")
        self.server = self.site.start_server()
        self.addCleanup(self.server.kill)

    def assert_clean_exit(self):
        self.assertEqual(self.server.process.wait(timeout=patient(5)), 0, self.server.exit_description())
        self.assertIn("[notice] signal received, exiting", self.server.error_log())

    def test_sigint(self):
        self.server.signal(signal.SIGINT)
        self.assert_clean_exit()

    def test_sigterm(self):
        self.server.signal(signal.SIGTERM)
        self.assert_clean_exit()

    def test_stops_with_clients_in_every_state(self):
        idle = Connection(self.site.port)
        self.addCleanup(idle.close)
        half_request = Connection(self.site.port)
        self.addCleanup(half_request.close)
        half_request.send(b"GET / HTTP/1.1\r\nHost: loc")
        keep_alive = Connection(self.site.port)
        self.addCleanup(keep_alive.close)
        self.assertEqual(keep_alive.request("GET", "/").status, 200)
        running_cgi = Connection(self.site.port)
        self.addCleanup(running_cgi.close)
        running_cgi.send(harness.build_request("GET", "/cgi-bin/sleep.py"))
        if harness.IS_LINUX:
            self.assertTrue(harness.wait_until(lambda: len(self.server.children()) == 1, 3))
            cgi = self.server.children()[0]
        self.server.signal(signal.SIGINT)
        self.assert_clean_exit()
        for connection in (idle, half_request, keep_alive, running_cgi):
            self.assertTrue(connection.wait_closed(2))
        if harness.IS_LINUX:
            # The CGI was killed and collected: nothing is left of it.
            self.assertTrue(harness.wait_until(lambda: not os.path.exists("/proc/%d" % cgi), 2))

    def test_stopped_and_continued(self):
        # Ctrl+Z then `fg`: the server goes on as if nothing happened.
        waiting = Connection(self.site.port)
        self.addCleanup(waiting.close)
        self.server.signal(signal.SIGSTOP)
        waiting.send(harness.build_request("GET", "/probe.txt"))
        time.sleep(0.3)
        self.server.signal(signal.SIGCONT)
        self.assertEqual(waiting.read_response().status, 200)
        with Connection(self.site.port) as connection:
            self.assertEqual(connection.request("GET", "/").status, 200)
        self.assertEqual(self.server.stop(), 0)

    def test_other_signals_while_serving(self):
        # Signals without a handler that do not end a process by default.
        for number in (signal.SIGCHLD, signal.SIGWINCH, signal.SIGURG, signal.SIGCONT):
            self.server.signal(number)
            with Connection(self.site.port) as connection:
                self.assertEqual(connection.request("GET", "/").status, 200)
        self.assertEqual(self.server.stop(), 0)


class Output(unittest.TestCase):
    """The log lines go to stdout and stderr; losing them must not stop the server."""

    def setUp(self):
        self.site = Site()
        self.addCleanup(self.site.remove)

    def serve_with(self, **streams):
        process = subprocess.Popen([harness.BINARY, self.site.config_path()], cwd=self.site.root,
                                   stdin=subprocess.DEVNULL, **streams)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        self.assertTrue(harness.wait_until(lambda: self.accepts(), 5), "the server did not start")
        return process

    def accepts(self):
        try:
            socket.create_connection((harness.HOST, self.site.port), timeout=0.5).close()
            return True
        except OSError:
            return False

    def assert_serves(self, process, requests=300):
        for _ in range(requests):
            with Connection(self.site.port) as connection:
                self.assertEqual(connection.request("GET", "/probe.txt", [("Connection", "close")]).status, 200)
        self.assertIsNone(process.poll(), "the server exited")
        process.send_signal(signal.SIGINT)
        self.assertEqual(process.wait(timeout=patient(5)), 0)

    def test_reader_of_the_log_went_away(self):
        # `./webserv | head -1`: the pipe has no reader any more; writing to it must not kill us.
        read_end, write_end = os.pipe()
        process = self.serve_with(stdout=write_end, stderr=write_end)
        os.close(write_end)
        os.close(read_end)
        self.assert_serves(process)

    def test_closed_stdout_and_stderr(self):
        # `./webserv >&- 2>&-`
        def close_output():
            os.close(1)
            os.close(2)
        process = self.serve_with(preexec_fn=close_output)
        self.assert_serves(process)

    def test_output_to_dev_full(self):
        # Every write fails with "no space left".
        if not os.path.exists("/dev/full"):
            self.skipTest("no /dev/full")
        with open("/dev/full", "w") as full:
            process = self.serve_with(stdout=full, stderr=full)
            self.assert_serves(process)


if __name__ == "__main__":
    unittest.main()
