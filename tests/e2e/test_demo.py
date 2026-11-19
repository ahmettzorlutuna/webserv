"""The configurations and the demo site that are handed in: what the evaluation looks at.

Every shipped configuration is started as it is (only its ports are replaced by free ones),
in a copy of `config/` and `www/`, so that nothing is written into the repository.

    python3 -m unittest discover -s tests/e2e -p test_demo.py -v
"""
import glob
import os
import re
import shutil
import tempfile
import unittest

import harness
from harness import Connection, Server, build_request, multipart


class Shipped(object):
    """A copy of the shipped files and one of their configurations, running on free ports."""

    def __init__(self, config_name):
        self.root = tempfile.mkdtemp(prefix="webserv_demo_", dir=os.environ.get("WEBSERV_TMP") or None)
        shutil.copytree(os.path.join(harness.REPO_ROOT, "config"), os.path.join(self.root, "config"))
        shutil.copytree(os.path.join(harness.REPO_ROOT, "www"), os.path.join(self.root, "www"))
        with open(os.path.join(self.root, "config", config_name)) as stream:
            text = stream.read()
        # 8080 and 8081 may be taken on this machine: every port gets a free one instead.
        self.ports = {}
        for port in sorted(set(re.findall(r"^\s*listen\s+(?:[\d.*]+:)?(\d+);", text, re.MULTILINE))):
            self.ports[int(port)] = harness.free_port()
            text = re.sub(r"(^\s*listen\s+(?:[\d.*]+:)?)%s;" % port, r"\g<1>%d;" % self.ports[int(port)],
                          text, flags=re.MULTILINE)
        with open(os.path.join(self.root, "config", config_name), "w") as stream:
            stream.write(text)
        self.server = Server(os.path.join("config", config_name), self.root)
        self.server.start()
        self.server.wait_ready(sorted(self.ports.values()))

    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def read(self, relative):
        with open(self.path(relative), "rb") as stream:
            return stream.read()

    def stop(self):
        status = self.server.stop() if self.server.is_alive() else None
        self.server.kill()
        shutil.rmtree(self.root, ignore_errors=True)
        return status


class DemoCase(unittest.TestCase):
    config = None           # the file in config/ the class runs
    port_in_config = 8080   # the port the requests of the class go to, as the file names it

    @classmethod
    def setUpClass(cls):
        cls.site = Shipped(cls.config)
        cls.port = cls.site.ports[cls.port_in_config]

    @classmethod
    def tearDownClass(cls):
        status = cls.site.stop()
        if status != 0:
            raise AssertionError("the server did not stop cleanly with %s: status %r" % (cls.config, status))

    def request(self, method, target, headers=None, body=None, port=None, timeout=15.0):
        with Connection(port or self.port, timeout=timeout) as connection:
            response = connection.request(method, target, headers, body)
        problems = harness.check_invariants(response, method)
        self.assertEqual(problems, [], "%s %s: %s" % (method, target, problems))
        return response

    def get(self, target, **options):
        return self.request("GET", target, **options)


class DefaultConfiguration(DemoCase):
    """config/default.conf with www/: the site of the defence."""

    config = "default.conf"

    def test_main_page_and_every_link_on_it(self):
        page = self.get("/")
        self.assertEqual(page.status, 200)
        self.assertEqual(page.body, self.site.read("www/main/index.html"))
        links = re.findall(r'href="([^"]+)"', page.text())
        self.assertTrue(links, "the main page links to nothing")
        for link in links:
            if link.startswith("http"):
                continue
            expected = (404,) if "missing" in link else (200, 301)
            self.assertIn(self.get(link).status, expected, "the link %s of the main page" % link)

    def test_head(self):
        response = self.request("HEAD", "/")
        self.assertEqual(response.status, 200)                      # `curl -I` works
        self.assertEqual(response.header("Content-Length"), str(len(self.site.read("www/main/index.html"))))

    def test_wrong_url_shows_the_custom_404_page(self):
        response = self.get("/missing")
        self.assertEqual(response.status, 404)
        self.assertEqual(response.body, self.site.read("www/main/errors/404.html"))

    def test_directory_listing(self):
        listing = self.get("/docs/")
        self.assertEqual(listing.status, 200)
        for name in os.listdir(self.site.path("www/main/docs")):
            self.assertIn(('">%s' % name).encode(), listing.body, name)
        self.assertEqual(self.get("/docs").header("Location"), "/docs/")

    def test_redirect(self):
        response = self.get("/old-page")
        self.assertEqual((response.status, response.header("Location")), (301, "/"))

    def test_example_of_the_subject(self):
        # "/kapouet is rooted to /tmp/www: /kapouet/pouic/toto/pouet is /tmp/www/pouic/toto/pouet"
        response = self.get("/kapouet/pouic/toto/pouet")
        self.assertEqual(response.status, 200)
        self.assertEqual(response.body, self.site.read("www/subject_root/pouic/toto/pouet"))

    def test_empty_page_for_siege(self):
        response = self.get("/empty.html")
        self.assertEqual((response.status, response.body), (200, b""))

    def test_methods_of_a_route(self):
        refused = self.request("POST", "/", body=b"x")
        self.assertEqual(refused.status, 405)
        self.assertEqual(refused.header("Allow"), "GET, HEAD")
        self.assertEqual(self.request("DELETE", "/index.html").status, 405)
        self.assertEqual(self.get("/").status, 200)                 # still there
        with Connection(self.port) as connection:
            connection.send(build_request("FOO", "/"))
            self.assertEqual(connection.read_response().status, 501)

    def test_upload_download_delete(self):
        created = self.request("POST", "/uploads/demo.txt", [("Content-Type", "text/plain")], b"uploaded in a test")
        self.assertEqual(created.status, 201)
        self.assertEqual(self.get("/uploads/demo.txt").body, b"uploaded in a test")
        self.assertIn(b"demo.txt", self.get("/uploads/").body)       # listed
        self.assertEqual(self.request("DELETE", "/uploads/demo.txt").status, 204)
        self.assertEqual(self.get("/uploads/demo.txt").status, 404)

    def test_upload_of_a_form(self):
        body, content_type = multipart([("file", "form-upload.png", b"\x89PNG\r\n\x1a\n" + b"\x00" * 64, "image/png")])
        created = self.request("POST", "/uploads", [("Content-Type", content_type)], body)
        self.assertEqual(created.status, 201)
        self.assertEqual(self.get("/uploads/form-upload.png").header("Content-Type"), "image/png")
        self.assertEqual(self.request("DELETE", "/uploads/form-upload.png").status, 204)

    def test_scripts(self):
        hello = self.get("/cgi-bin/hello.py?name=Evaluator")
        self.assertEqual(hello.status, 200)
        self.assertIn(b"Hello, Evaluator!", hello.body)
        form = self.request("POST", "/cgi-bin/form.py", [("Content-Type", "application/x-www-form-urlencoded")],
                            b"name=Ali&message=merhaba")
        self.assertIn(b"<li>name = Ali</li>", form.body)
        self.assertIn(b"directory: cgi-bin", self.get("/cgi-bin/cwd.py").body)
        self.assertIn(b"PATH_INFO=/cgi-bin/env.py", self.get("/cgi-bin/env.py").body)

    def test_script_with_an_error_shows_the_custom_page(self):
        response = self.get("/cgi-bin/error.py")
        self.assertEqual(response.status, 502)
        self.assertEqual(response.body, self.site.read("www/main/errors/50x.html"))

    def test_virtual_host_and_second_port(self):
        main = self.get("/")
        other = self.request("GET", "/", [("Host", "example.com")])
        self.assertEqual(other.status, 200)
        self.assertEqual(other.body, self.site.read("www/second/index.html"))
        self.assertNotEqual(other.body, main.body)
        second = self.request("GET", "/", port=self.site.ports[8081])
        self.assertEqual(second.body, self.site.read("www/second/index.html"))


class SmallBody(DemoCase):
    """config/small_body.conf: a body limit of 10 bytes."""

    config = "small_body.conf"

    def test_body_of_the_limit_and_over_it(self):
        fits = self.request("POST", "/uploads/ok.txt", [("Content-Type", "text/plain")], b"0123456789")
        self.assertEqual(fits.status, 201)
        with Connection(self.port) as connection:
            connection.send(build_request("POST", "/uploads/big.txt", [("Content-Type", "text/plain")],
                                          b"BODY IS HERE, longer than the limit"))
            refused = connection.read_response()
        self.assertEqual(refused.status, 413)
        self.assertFalse(os.path.exists(self.site.path("www/main/uploads/big.txt")))

    def test_location_with_its_own_limit(self):
        accepted = self.request("POST", "/cgi-bin/form.py", body=b"name=longer+than+ten+bytes")
        self.assertEqual(accepted.status, 200)
        with Connection(self.port) as connection:
            connection.send(build_request("POST", "/cgi-bin/form.py", body=b"x" * 1025))
            self.assertEqual(connection.read_response().status, 413)


class NoErrorPages(DemoCase):
    """config/no_error_pages.conf: the pages the server makes itself."""

    config = "no_error_pages.conf"

    def assert_built_in(self, response, title):
        self.assertIn(("<center><h1>%s</h1></center>" % title).encode(), response.body)
        self.assertIn(b"<center>webserv/1.0</center>", response.body)

    def test_built_in_pages(self):
        missing = self.get("/missing")
        self.assertEqual(missing.status, 404)
        self.assert_built_in(missing, "404 Not Found")
        self.assert_built_in(self.request("DELETE", "/"), "405 Method Not Allowed")
        self.assert_built_in(self.get("/cgi-bin/error.py"), "502 Bad Gateway")


class ShippedFiles(unittest.TestCase):
    """What the configurations name has to be in the repository."""

    def configurations(self):
        return sorted(glob.glob(os.path.join(harness.REPO_ROOT, "config", "*.conf")))

    def test_every_path_of_a_configuration_exists(self):
        self.assertTrue(self.configurations())
        for path in self.configurations():
            with open(path) as stream:
                text = re.sub(r"#.*", "", stream.read())
            roots = re.findall(r"\b(?:root|alias|upload_store)\s+(\S+);", text)
            self.assertTrue(roots, path)
            for directory in roots:
                self.assertTrue(os.path.isdir(os.path.join(harness.REPO_ROOT, directory)),
                                "%s names the directory %s, which is not in the repository" % (path, directory))
            server_root = re.search(r"\broot\s+(\S+);", text).group(1)
            for page in re.findall(r"\berror_page\s+[\d\s]+(\S+);", text):
                self.assertTrue(os.path.isfile(os.path.join(harness.REPO_ROOT, server_root, page.lstrip("/"))),
                                "%s names the error page %s, which is not in the repository" % (path, page))
            for interpreter in re.findall(r"\bcgi\s+\S+\s+(\S+);", text):
                self.assertTrue(os.access(interpreter, os.X_OK), "%s: %s cannot be run" % (path, interpreter))

    def test_every_bad_configuration_says_what_it_expects(self):
        for path in sorted(glob.glob(os.path.join(harness.REPO_ROOT, "config", "bad", "*.conf"))):
            with open(path) as stream:
                self.assertTrue(stream.readline().startswith("# Expected: "), path)


if __name__ == "__main__":
    unittest.main()
