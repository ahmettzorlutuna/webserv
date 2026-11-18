"""CGI against the real server: what a script is given, what it may answer, and what
happens when it is slow, broken or left alone by its client.

    python3 -m unittest discover -s tests/e2e -p test_cgi.py -v
"""
import os
import threading
import time
import unittest

import harness
from harness import WebservTestCase, build_request, chunked

NOT_ROOT = unittest.skipIf(os.geteuid() == 0, "root can read every file")
CGI_TIMEOUT = 10            # seconds a script may stay silent before the answer is 504

# Answers with its standard input, byte for byte.
ECHO = """\
import os, sys
data = sys.stdin.buffer.read()
sys.stdout.buffer.write(b"Content-Type: application/octet-stream\\r\\n\\r\\n" + data)
"""

# Answers with the number of bytes it was given.
COUNT = """\
import sys
data = sys.stdin.buffer.read()
sys.stdout.write("Content-Type: text/plain\\r\\n\\r\\nread %d bytes" % len(data))
"""


def environment_of(response):
    """The variables env.py printed, as a dict."""
    variables = {}
    for line in response.text().splitlines():
        name, _, value = line.partition("=")
        variables[name] = value
    return variables


class CgiCase(WebservTestCase):
    def assert_no_children(self, timeout=3.0):
        """Every CGI process is gone, also as a zombie."""
        if self.server.children() is None:
            return                                      # no /proc on this system
        gone = harness.wait_until(lambda: not self.server.children(), timeout)
        self.assertTrue(gone, "children of the server are left: %r" % self.server.children())


class Environment(CgiCase):
    """The variables of RFC 3875 a script finds in its environment."""

    server_options = {"environment": {"PATH": os.environ.get("PATH", ""), "SERVER_SECRET": "must not leak",
                                      "HTTP_PROXY": "http://set.for.the.server"}}

    def test_variables_of_a_get(self):
        response = self.get("/cgi-bin/env.py?name=Ali&x=%20y+z", headers=[("User-Agent", "e2e/1.0")])
        self.assert_status(response, 200)
        self.assertEqual(response.header("Content-Type"), "text/plain; charset=utf-8")
        variables = environment_of(response)
        expected = {
            "GATEWAY_INTERFACE": "CGI/1.1",
            "SERVER_PROTOCOL": "HTTP/1.1",
            "SERVER_SOFTWARE": "webserv/1.0",
            "SERVER_NAME": "localhost",
            "SERVER_PORT": str(self.port),
            "REMOTE_ADDR": "127.0.0.1",
            "REQUEST_METHOD": "GET",
            "SCRIPT_NAME": "/cgi-bin/env.py",
            "SCRIPT_FILENAME": "env.py",
            "PATH_INFO": "/cgi-bin/env.py",                 # the whole path: the 42 tester needs it
            "REQUEST_URI": "/cgi-bin/env.py?name=Ali&x=%20y+z",
            "QUERY_STRING": "name=Ali&x=%20y+z",            # as sent, not decoded
            "REDIRECT_STATUS": "200",
            "HTTP_HOST": "localhost",
            "HTTP_USER_AGENT": "e2e/1.0",
        }
        for name in sorted(expected):
            self.assertEqual(variables.get(name), expected[name], name)
        self.assertNotIn("CONTENT_LENGTH", variables)
        self.assertNotIn("CONTENT_TYPE", variables)

    def test_nothing_of_the_server_environment_reaches_the_script(self):
        variables = environment_of(self.get("/cgi-bin/env.py"))
        self.assertNotIn("SERVER_SECRET", variables)
        self.assertNotIn("HTTP_PROXY", variables)
        self.assertNotIn("PATH", variables)
        self.assertNotIn("HOME", variables)

    def test_request_headers_become_http_variables(self):
        variables = environment_of(self.get("/cgi-bin/env.py", headers=[
            ("X-Custom-Header", "custom value"), ("Accept", "*/*"), ("Cookie", "a=1; b=2"),
            ("x-lower", "lower"), ("Authorization", "Basic dXNlcjpwYXNz")]))
        self.assertEqual(variables.get("HTTP_X_CUSTOM_HEADER"), "custom value")
        self.assertEqual(variables.get("HTTP_ACCEPT"), "*/*")
        self.assertEqual(variables.get("HTTP_COOKIE"), "a=1; b=2")
        self.assertEqual(variables.get("HTTP_X_LOWER"), "lower")
        self.assertEqual(variables.get("HTTP_AUTHORIZATION"), "Basic dXNlcjpwYXNz")

    def test_headers_that_could_mislead_a_script_do_not_reach_it(self):
        variables = environment_of(self.request("POST", "/cgi-bin/env.py", [
            ("Proxy", "http://evil.test"),                  # HTTP_PROXY would be used as a proxy
            ("X_Underscore", "poses as X-Underscore"),
            ("Request-Method", "DELETE"), ("Content-Type", "text/plain")], b"body"))
        self.assertNotIn("HTTP_PROXY", variables)
        self.assertNotIn("HTTP_X_UNDERSCORE", variables)
        self.assertNotIn("HTTP_CONTENT_TYPE", variables)
        self.assertNotIn("HTTP_CONTENT_LENGTH", variables)
        self.assertEqual(variables.get("REQUEST_METHOD"), "POST")
        self.assertEqual(variables.get("HTTP_REQUEST_METHOD"), "DELETE")

    def test_variables_of_a_post(self):
        variables = environment_of(self.request("POST", "/cgi-bin/env.py", [
            ("Content-Type", "application/x-www-form-urlencoded")], b"a=1&b=2"))
        self.assertEqual(variables.get("REQUEST_METHOD"), "POST")
        self.assertEqual(variables.get("CONTENT_LENGTH"), "7")
        self.assertEqual(variables.get("CONTENT_TYPE"), "application/x-www-form-urlencoded")

    def test_chunked_body_is_announced_with_its_real_length(self):
        variables = environment_of(self.request("POST", "/cgi-bin/env.py", [("Transfer-Encoding", "chunked")],
                                                chunked(b"hello chunked world", [3])))
        self.assertEqual(variables.get("CONTENT_LENGTH"), "19")
        self.assertNotIn("HTTP_TRANSFER_ENCODING", variables)

    def test_path_with_escapes(self):
        self.site.script("my script.py", self.site.read("www/main/cgi-bin/env.py"))
        variables = environment_of(self.get("/cgi-bin/my%20script.py?q=%41"))
        self.assertEqual(variables.get("PATH_INFO"), "/cgi-bin/my script.py")        # decoded
        self.assertEqual(variables.get("REQUEST_URI"), "/cgi-bin/my%20script.py?q=%41")
        self.assertEqual(variables.get("SCRIPT_FILENAME"), "my script.py")
        self.assertEqual(variables.get("QUERY_STRING"), "q=%41")

    def test_server_name_of_a_virtual_host(self):
        # The name of the configuration, not what the client put into Host.
        variables = environment_of(self.get("/cgi-bin/env.py", headers=[("Host", "LocalHost:1234")]))
        self.assertEqual(variables.get("SERVER_NAME"), "localhost")
        self.assertEqual(variables.get("HTTP_HOST"), "LocalHost:1234")


class Answers(CgiCase):
    """What a script may print, and how it becomes the HTTP answer."""

    @classmethod
    def build_site(cls, site):
        site.script("echo.py", ECHO)
        site.script("count.py", COUNT)
        site.script("status.py", "print('Status: 404 Not Found\\nContent-Type: text/plain\\n\\nno such thing', end='')\n")
        site.script("created.py", "print('Status: 201 Created\\r\\nLocation: /new/thing\\r\\n\\r\\nmade', end='')\n")
        site.script("redirect.py", "print('Location: /elsewhere\\r\\n\\r\\n', end='')\n")
        site.script("lf.py", "print('Content-Type: text/plain\\n\\nonly line feeds', end='')\n")
        site.script("no_type.py", "print('X-Made-By: script\\r\\n\\r\\n<p>typed by default</p>', end='')\n")
        site.script("cookies.py", "print('Content-Type: text/plain\\r\\nSet-Cookie: a=1\\r\\nSet-Cookie: b=2\\r\\n"
                                  "X-Custom: kept\\r\\n\\r\\ncookies', end='')\n")
        site.script("lying.py", "print('Content-Type: text/plain\\r\\nContent-Length: 3\\r\\nConnection: close\\r\\n"
                                "Transfer-Encoding: chunked\\r\\n\\r\\nmuch longer than three', end='')\n")
        site.script("empty_body.py", "print('Content-Type: text/plain\\r\\n\\r\\n', end='')\n")
        site.script("exit3.py", "import sys\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nanswered')\n"
                                "sys.stdout.flush()\nsys.exit(3)\n")
        site.script("stderr.py", "import sys\nsys.stderr.write('a warning of the script\\n')\n"
                                 "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nfine')\n")
        site.script("big.py", "import sys\nsys.stdout.buffer.write(b'Content-Type: application/octet-stream\\r\\n\\r\\n')\n"
                              "for _ in range(20):\n    sys.stdout.buffer.write(b'0123456789abcdef' * 65536)\n")
        site.script("run.sh", "printf 'Content-Type: text/plain\\r\\n\\r\\nshell says %s' \"$REQUEST_METHOD\"\n")
        site.extra_locations = """\
    location /scripts {
        alias ROOT/www/main/cgi-bin;
        allow_methods GET POST DELETE;
        client_max_body_size 4m;
        cgi .py PYTHON;
        cgi .sh /bin/sh;
    }
""".replace("ROOT", site.root).replace("PYTHON", harness.PYTHON)

    def test_hello(self):
        response = self.get("/cgi-bin/hello.py?name=Ali")
        self.assert_status(response, 200)
        self.assertEqual(response.header("Content-Type"), "text/html; charset=utf-8")
        self.assertIn(b"<h1>Hello, Ali!</h1>", response.body)
        self.assertEqual(response.header("Connection"), "keep-alive")

    def test_script_runs_in_its_own_directory(self):
        response = self.get("/cgi-bin/cwd.py")
        self.assert_status(response, 200)
        self.assertIn("directory: cgi-bin", response.text())
        self.assertIn(self.site.read("www/main/cgi-bin/data.txt").decode().strip(), response.text())

    def test_the_source_of_a_script_is_never_sent(self):
        for method in ("GET", "HEAD", "POST"):
            response = self.request(method, "/cgi-bin/hello.py", body=b"" if method == "POST" else None)
            self.assertNotIn(b"import html", response.body)
            self.assertNotIn(b"os.environ", response.body)

    def test_other_files_of_the_directory_are_plain_files(self):
        response = self.get("/cgi-bin/data.txt")
        self.assert_status(response, 200)
        self.assertEqual(response.body, self.site.read("www/main/cgi-bin/data.txt"))

    def test_post_body_reaches_the_script(self):
        response = self.request("POST", "/cgi-bin/form.py", [("Content-Type", "application/x-www-form-urlencoded")],
                                b"name=Ali&message=hello+world")
        self.assert_status(response, 200)
        self.assertIn(b"<li>name = Ali</li>", response.body)
        self.assertIn(b"<li>message = hello world</li>", response.body)

    def test_every_byte_value_goes_in_and_comes_back(self):
        body = bytes(bytearray(range(256))) * 2048                  # 512 KiB: more than a pipe holds
        response = self.request("POST", "/cgi-bin/echo.py", body=body, timeout=20)
        self.assert_status(response, 200)
        self.assertTrue(response.body == body, "the body changed on its way through the script")

    def test_chunked_body_is_given_without_its_chunk_lines(self):
        body = b"0123456789" * 5000
        response = self.request("POST", "/cgi-bin/echo.py", [("Transfer-Encoding", "chunked")],
                                chunked(body, [1, 10, 100, 1000]), timeout=20)
        self.assert_status(response, 200)
        self.assertTrue(response.body == body)

    def test_empty_post_gives_the_script_an_empty_input(self):
        self.assertEqual(self.request("POST", "/cgi-bin/count.py", body=b"").body, b"read 0 bytes")
        self.assertEqual(self.get("/cgi-bin/count.py").body, b"read 0 bytes")
        no_length = self.raw(b"POST /cgi-bin/count.py HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        self.assertTrue(no_length.endswith(b"read 0 bytes"), no_length[-80:])

    def test_body_at_the_limit_of_the_location(self):
        at_limit = self.request("POST", "/cgi-bin/count.py", body=b"x" * (1024 * 1024), timeout=20)
        self.assertEqual(at_limit.body, b"read 1048576 bytes")
        over = self.request("POST", "/cgi-bin/count.py", body=b"x" * (1024 * 1024 + 1), timeout=20, check=False)
        self.assert_status(over, 413)
        bigger = self.request("POST", "/scripts/count.py", body=b"x" * (3 * 1024 * 1024), timeout=20)
        self.assertEqual(bigger.body, b"read 3145728 bytes")

    def test_head_runs_the_script_and_sends_no_body(self):
        response = self.request("HEAD", "/cgi-bin/hello.py?name=Ali")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"")
        self.assertEqual(response.header("Content-Length"), str(len(self.get("/cgi-bin/hello.py?name=Ali").body)))

    def test_status_header(self):
        response = self.get("/cgi-bin/status.py")
        self.assert_status(response, 404)
        self.assertEqual(response.reason, "Not Found")
        self.assertEqual(response.body, b"no such thing")           # the script's page, not ours
        created = self.get("/cgi-bin/created.py")
        self.assert_status(created, 201)
        self.assertEqual(created.header("Location"), "/new/thing")
        self.assertEqual(created.body, b"made")

    def test_location_without_status_is_a_redirect(self):
        response = self.get("/cgi-bin/redirect.py")
        self.assert_status(response, 302)
        self.assertEqual(response.header("Location"), "/elsewhere")

    def test_line_feeds_alone_end_the_header_lines(self):
        response = self.get("/cgi-bin/lf.py")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"only line feeds")

    def test_default_content_type(self):
        response = self.get("/cgi-bin/no_type.py")
        self.assertEqual(response.header("Content-Type"), "text/html")
        self.assertEqual(response.header("X-Made-By"), "script")

    def test_headers_of_the_script_are_kept(self):
        response = self.get("/cgi-bin/cookies.py")
        self.assertEqual(response.all("Set-Cookie"), ["a=1", "b=2"])
        self.assertEqual(response.header("X-Custom"), "kept")

    def test_headers_that_belong_to_the_server_are_replaced(self):
        response = self.get("/cgi-bin/lying.py")                    # checks the invariants
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"much longer than three")
        self.assertEqual(response.header("Content-Length"), "22")
        self.assertEqual(response.header("Connection"), "keep-alive")

    def test_answer_without_a_body(self):
        response = self.get("/cgi-bin/empty_body.py")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"")

    def test_exit_status_and_stderr_do_not_change_the_answer(self):
        self.assertEqual(self.get("/cgi-bin/exit3.py").body, b"answered")
        self.assertEqual(self.get("/cgi-bin/stderr.py").body, b"fine")
        self.assertIn("a warning of the script", self.server.error_log())    # visible in the error log

    def test_big_answer(self):
        response = self.get("/cgi-bin/big.py", timeout=30)
        self.assert_status(response, 200)
        self.assertEqual(len(response.body), 20 * 16 * 65536)       # about 21 MB
        self.assertTrue(response.body == b"0123456789abcdef" * (20 * 65536))

    def test_second_interpreter_of_a_location(self):
        self.assertEqual(self.get("/scripts/run.sh").body, b"shell says GET")
        self.assertEqual(self.request("POST", "/scripts/run.sh", body=b"x").body, b"shell says POST")
        self.assertIn(b"Hello, world!", self.get("/scripts/hello.py").body)
        # In /cgi-bin only .py is a script: the shell file is just a file there.
        self.assertEqual(self.get("/cgi-bin/run.sh").body, self.site.read("www/main/cgi-bin/run.sh"))

    def test_a_script_is_run_for_every_allowed_method(self):
        # DELETE is allowed in /scripts: the script answers it, the file stays.
        response = self.request("DELETE", "/scripts/run.sh")
        self.assertEqual(response.body, b"shell says DELETE")
        self.assertTrue(os.path.exists(self.site.path("www/main/cgi-bin/run.sh")))
        self.assert_status(self.request("DELETE", "/cgi-bin/hello.py"), 405)     # not allowed there

    def test_keep_alive_and_pipelining_around_a_script(self):
        connection = self.connect(timeout=20)
        connection.send(build_request("GET", "/cgi-bin/hello.py?name=one")
                        + build_request("POST", "/cgi-bin/count.py", body=b"12345")
                        + build_request("GET", "/probe.txt")
                        + build_request("GET", "/cgi-bin/hello.py?name=two"))
        self.assertIn(b"Hello, one!", connection.read_response().body)
        self.assertEqual(connection.read_response().body, b"read 5 bytes")
        self.assertEqual(connection.read_response().body, b"alive\n")
        self.assertIn(b"Hello, two!", connection.read_response().body)
        self.assert_no_children()


class Failures(CgiCase):
    """Scripts that are missing, broken or wrong: an error answer, and the server goes on."""

    @classmethod
    def build_site(cls, site):
        site.script("garbage.py", "print('this is not a CGI answer')\n")
        site.script("headers_only.py", "print('Content-Type: text/plain', end='')\n")
        site.script("bad_status.py", "print('Status: 99 Too Low\\r\\nContent-Type: text/plain\\r\\n\\r\\nx')\n")
        site.script("silent.py", "pass\n")
        site.script("syntax.py", "this is not python (\n")
        site.script("killed.py", "import os, signal\nos.kill(os.getpid(), signal.SIGKILL)\n")
        site.script("half.py", "import os, signal, sys\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nhalf')\n"
                               "sys.stdout.flush()\nos.kill(os.getpid(), signal.SIGSEGV)\n")
        site.script("too_much.py", "import os, sys\nos.dup2(os.open(os.devnull, os.O_WRONLY), 2)\n"
                                   "sys.stdout.buffer.write(b'Content-Type: text/plain\\r\\n\\r\\n')\n"
                                   "for _ in range(130):\n    sys.stdout.buffer.write(b'x' * (1024 * 1024))\n")
        site.script("secret.py", "print('Content-Type: text/plain\\r\\n\\r\\nsecret')\n")
        os.chmod(site.path("www/main/cgi-bin/secret.py"), 0o000)
        os.makedirs(site.path("www/main/cgi-bin/folder.py"))
        site.write("www/main/cgi-bin/script.rb", "puts 'never runs'\n")
        site.write("www/main/errors/50x.html", "custom 50x page\n")
        site.extra_locations = """\
    location /no-interpreter {
        alias ROOT/www/main/cgi-bin;
        cgi .rb /nonexistent/ruby;
        cgi .py /dev/null;
    }
""".replace("ROOT", site.root)

    def assert_bad_gateway(self, target, **options):
        response = self.get(target, **options)
        self.assert_status(response, 502)
        self.assertEqual(response.body, b"custom 50x page\n", target)      # the error_page of the server
        self.assertEqual(response.header("Connection"), "keep-alive")
        return response

    def test_script_that_crashes_before_it_answers(self):
        self.assert_bad_gateway("/cgi-bin/error.py")
        self.assertIn("RuntimeError: boom", self.server.error_log())       # an error is visible

    def test_output_that_is_no_answer(self):
        for name in ("garbage.py", "headers_only.py", "bad_status.py", "silent.py", "syntax.py", "killed.py"):
            self.assert_bad_gateway("/cgi-bin/" + name)
        self.assert_no_children()

    def test_script_that_dies_after_its_answer(self):
        # The headers and the body were complete when it died: the answer counts.
        self.assertEqual(self.get("/cgi-bin/half.py").body, b"half")

    def test_more_output_than_the_server_keeps(self):
        self.assert_bad_gateway("/cgi-bin/too_much.py", timeout=60)        # 130 MB, the limit is 128
        self.assert_no_children()

    def test_script_that_does_not_exist(self):
        # The program is asked (the 42 tester needs that); python has no answer: not found.
        for target in ("/cgi-bin/nope.py", "/cgi-bin/nope.py?x=1", "/cgi-bin/missing-directory/nope.py"):
            response = self.get(target)
            self.assert_status(response, 404)
            self.assertEqual(response.body, self.site.read("www/main/errors/404.html"), target)
        self.assert_status(self.request("POST", "/cgi-bin/nope.py", body=b"x"), 404)
        self.assert_no_children()

    def test_directory_with_the_name_of_a_script(self):
        self.assert_status(self.get("/cgi-bin/folder.py"), 404)
        self.assert_status(self.get("/cgi-bin/folder.py/"), 404)

    @NOT_ROOT
    def test_script_that_cannot_be_read(self):
        self.assert_status(self.get("/cgi-bin/secret.py"), 403)

    def test_interpreter_that_cannot_be_run(self):
        self.assert_bad_gateway("/no-interpreter/script.rb")               # no such program
        self.assert_bad_gateway("/no-interpreter/hello.py")                # not a program
        self.assertIn('execve() "/nonexistent/ruby" failed', self.server.error_log())
        self.assert_no_children()

    def test_errors_do_not_stop_the_next_request(self):
        connection = self.connect(timeout=20)
        for target, status in (("/cgi-bin/error.py", 502), ("/cgi-bin/hello.py", 200), ("/cgi-bin/nope.py", 404),
                               ("/cgi-bin/garbage.py", 502), ("/probe.txt", 200)):
            self.assertEqual(connection.request("GET", target).status, status, target)


class SlowScripts(CgiCase):
    """The time limit of a script is a limit on its silence."""

    @classmethod
    def build_site(cls, site):
        site.script("late.py", "import sys, time\ntime.sleep(2)\n"
                               "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nlate but fine')\n")
        # Never silent for long, but busy for longer than the limit.
        site.script("busy.py", "import sys, time\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\n')\n"
                               "for second in range(13):\n    sys.stdout.write('%d ' % second)\n"
                               "    sys.stdout.flush()\n    time.sleep(1)\n")
        site.script("sleeper.py", "import time\ntime.sleep(600)\n")
        site.script("starts_then_hangs.py", "import sys, time\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\npart')\n"
                                            "sys.stdout.flush()\ntime.sleep(600)\n")
        site.script("closes_then_stays.py", "import os, sys, time\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\ndone')\n"
                                            "sys.stdout.flush()\nos.close(1)\ntime.sleep(600)\n")
        site.script("ignores_input.py", "import sys\nsys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nnot interested')\n")

    def test_slow_script_within_the_limit(self):
        started = time.time()
        response = self.get("/cgi-bin/late.py", timeout=20)
        self.assertEqual(response.body, b"late but fine")
        self.assertGreater(time.time() - started, 1.5)

    def test_server_answers_others_while_a_script_runs(self):
        slow = self.connect(timeout=20)
        slow.send(build_request("GET", "/cgi-bin/late.py"))
        started = time.time()
        for _ in range(50):
            self.assertEqual(self.get("/probe.txt").body, b"alive\n")
        self.assertLess(time.time() - started, 1.5, "the server waited for the script")
        self.assertEqual(slow.read_response().body, b"late but fine")

    def test_script_that_closes_its_output_and_stays(self):
        # The answer is complete when stdout closes; the process is stopped, not waited for.
        started = time.time()
        self.assertEqual(self.get("/cgi-bin/closes_then_stays.py", timeout=20).body, b"done")
        self.assertLess(time.time() - started, 5)
        self.assert_no_children()

    def test_script_that_does_not_read_its_input(self):
        response = self.request("POST", "/cgi-bin/ignores_input.py", body=b"x" * (1024 * 1024), timeout=20)
        self.assertEqual(response.body, b"not interested")
        self.assert_no_children()

    def test_the_time_limit(self):
        # Four requests at once, so that the test waits for the limit only once:
        #  - two scripts that say nothing, and one that says a little and then nothing: 504;
        #  - one that is busy for 13 seconds but never silent: its whole answer.
        results = {}

        def fetch(name):
            started = time.time()
            try:
                with harness.Connection(self.port, timeout=40) as connection:
                    response = connection.request("GET", "/cgi-bin/" + name)
                results[name] = (response.status, response.body, time.time() - started,
                                 harness.check_invariants(response))
            except harness.HttpError as error:
                results[name] = (None, repr(error), time.time() - started, [])

        names = ("infinite.py", "sleeper.py", "starts_then_hangs.py", "busy.py")
        threads = [threading.Thread(target=fetch, args=(name,)) for name in names]
        for thread in threads:
            thread.start()
        time.sleep(1)
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")           # not blocked meanwhile
        for thread in threads:
            thread.join()

        for name in ("infinite.py", "sleeper.py", "starts_then_hangs.py"):
            status, body, seconds, problems = results[name]
            self.assertEqual(status, 504, "%s: %r" % (name, body))
            self.assertEqual(problems, [], name)
            self.assertGreaterEqual(seconds, CGI_TIMEOUT - 1.5, name)
            self.assertLess(seconds, CGI_TIMEOUT + 5, name)
        status, body, seconds, problems = results["busy.py"]
        self.assertEqual(status, 200, body)
        self.assertEqual(body, b"".join(b"%d " % second for second in range(13)))
        self.assertGreater(seconds, CGI_TIMEOUT + 2)
        self.assertIn("CGI timed out", self.server.error_log())
        self.assert_no_children()                                           # the three were killed


class ClientsThatLeave(CgiCase):
    """A script whose client is gone is stopped; one whose client only stopped sending is not."""

    @classmethod
    def build_site(cls, site):
        site.script("late.py", "import sys, time\ntime.sleep(2)\n"
                               "sys.stdout.write('Content-Type: text/plain\\r\\n\\r\\nlate but fine')\n")
        site.script("sleeper.py", "import time\ntime.sleep(600)\n")
        site.script("count.py", COUNT)

    def running_scripts(self):
        return self.server.children() or []

    @harness.linux_only
    def test_reset_stops_the_script(self):
        connection = self.connect()
        connection.send(build_request("GET", "/cgi-bin/sleeper.py"))
        self.assertTrue(harness.wait_until(lambda: len(self.running_scripts()) == 1, 3))
        connection.reset()
        self.assert_no_children(timeout=3)

    def test_half_close_still_gets_the_answer(self):
        # `nc` ends its side when its input ends and then waits for the answer.
        answer = self.raw(build_request("GET", "/cgi-bin/late.py", [("Connection", "close")]),
                          half_close=True, timeout=20)
        self.assertTrue(answer.startswith(b"HTTP/1.1 200 OK\r\n"), answer[:80])
        self.assertTrue(answer.endswith(b"late but fine"))

    def test_many_scripts_at_once(self):
        results = []
        lock = threading.Lock()

        def fetch(index):
            body = ("%d" % index).encode() * (index + 1)
            try:
                with harness.Connection(self.port, timeout=60) as connection:
                    response = connection.request("POST", "/cgi-bin/count.py", body=body)
                outcome = (response.status, response.body == ("read %d bytes" % len(body)).encode())
            except (harness.HttpError, OSError) as error:
                outcome = (repr(error), False)
            with lock:
                results.append(outcome)

        threads = [threading.Thread(target=fetch, args=(index,)) for index in range(40)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(sorted(set(results), key=str), [(200, True)])
        self.assert_no_children()

    @harness.linux_only
    def test_nothing_is_left_open_after_the_scripts(self):
        before = self.server.open_fds()
        for _ in range(20):
            self.get("/cgi-bin/count.py")
            self.get("/cgi-bin/nope.py")
        self.assert_no_children()
        self.assertTrue(harness.wait_until(lambda: self.server.open_fds() == before, 3),
                        "open fds changed: %r -> %r" % (before, self.server.open_fds()))


if __name__ == "__main__":
    unittest.main()
