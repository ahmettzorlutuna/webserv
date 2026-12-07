"""The configurations and the demo site that are handed in: what the evaluation looks at.

Every shipped configuration is started as it is (only its ports are replaced by free ones),
in a copy of `config/` and `www/`, so that nothing is written into the repository.

    python3 -m unittest discover -s tests/e2e -p test_demo.py -v
"""
import glob
import os
import re
import shutil
import struct
import tempfile
import unittest
import zlib
from urllib.parse import urljoin, urlsplit

import harness
from harness import Connection, Server, build_request, multipart

# The directories of www/ and how config/default.conf serves them: the port and the address
# of the directory itself.
SITES = ((8080, "/", "main"), (8080, "/kapouet/", "subject_root"), (8081, "/", "second"))
# The endings every shipped configuration gives to an interpreter in /cgi-bin: such a file is
# run, not sent.
SCRIPTS = (".py", ".pl")
# What a page links to in order to show an error.
ERRORS_ON_PURPOSE = {"/missing": 404, "/cgi-bin/error.py": 502}
# The script that never answers is stopped after ten seconds. Its link is not followed here:
# test_cgi.py waits for that 504, with the same file.
NOT_FOLLOWED = ("/cgi-bin/infinite.py",)
# The type a file is sent with, by the end of its name.
TYPES = {".html": "text/html", ".css": "text/css", ".js": "application/javascript",
         ".json": "application/json", ".txt": "text/plain", ".png": "image/png",
         ".svg": "image/svg+xml", ".ico": "image/x-icon"}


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

    def files_of(self, directory):
        """The files of a site a client may ask for, as paths below www/<directory>."""
        found = []
        top = self.site.path("www", directory)
        for folder, folders, names in os.walk(top):
            folders[:] = [name for name in folders if name != "uploads"]
            for name in names:
                if name.startswith(".") or (os.path.basename(folder) == "cgi-bin" and name.endswith(SCRIPTS)):
                    continue                                    # hidden, or a script: it is run, not sent
                found.append(os.path.relpath(os.path.join(folder, name), top).replace(os.sep, "/"))
        return sorted(found)

    def test_main_page(self):
        page = self.get("/")
        self.assertEqual(page.status, 200)
        self.assertEqual(page.header("Content-Type"), "text/html")
        self.assertEqual(page.body, self.site.read("www/main/index.html"))

    def test_every_page_has_the_same_menu(self):
        expected = ["/", "/about.html", "/upload.html", "/cgi.html", "/docs/"]
        with_menu = []
        for port, prefix, directory in SITES:
            for relative in self.files_of(directory):
                if not relative.endswith(".html"):
                    continue
                page = self.site.read("www/%s/%s" % (directory, relative)).decode("utf-8")
                menu = re.search(r"<nav>(.*?)</nav>", page, re.DOTALL)
                if not menu:
                    continue
                with_menu.append(directory + "/" + relative)
                self.assertEqual(re.findall(r'href="([^"]+)"', menu.group(1)), expected, with_menu[-1])
                # The page a visitor is on is marked in the menu, and no other one.
                own = prefix + ("" if relative == "index.html" else relative)
                marked = re.findall(r'<a class="here" href="([^"]+)">', menu.group(1))
                self.assertEqual(marked, [own] if own in expected else [], with_menu[-1])
        self.assertEqual(with_menu, ["main/about.html", "main/cgi.html", "main/errors/404.html", "main/errors/50x.html",
                                     "main/index.html", "main/upload.html", "subject_root/index.html"])

    def test_every_file_of_the_sites_is_sent_as_it_is(self):
        for port, prefix, directory in SITES:
            files = self.files_of(directory)
            self.assertIn("index.html", files)
            for relative in files:
                response = self.get(prefix + relative, port=self.site.ports[port])
                where = "www/%s/%s" % (directory, relative)
                self.assertEqual(response.status, 200, where)
                self.assertTrue(response.body == self.site.read("www/%s/%s" % (directory, relative)), where)
                expected = TYPES.get(os.path.splitext(relative)[1], "application/octet-stream")
                self.assertEqual(response.header("Content-Type"), expected, where)

    def test_everything_a_page_refers_to_is_there(self):
        # Links, pictures, stylesheets, scripts and the addresses forms send to, on every page.
        followed = 0
        for port, prefix, directory in SITES:
            for relative in self.files_of(directory):
                if not relative.endswith(".html"):
                    continue
                page = self.get(prefix + relative, port=self.site.ports[port])
                for reference in re.findall(r'\b(?:href|src|action)="([^"]*)"', page.text()):
                    where = "%s in www/%s/%s" % (reference, directory, relative)
                    target = urlsplit(urljoin("http://localhost:%d%s%s" % (port, prefix, relative), reference))
                    # A machine at the defence may have no network: nothing comes from elsewhere.
                    self.assertEqual(target.hostname, "localhost", where)
                    self.assertIn(target.port, self.site.ports, where)
                    address = target.path + ("?" + target.query if target.query else "")
                    if address in NOT_FOLLOWED:
                        self.assertTrue(os.path.isfile(self.site.path("www/main", address.lstrip("/"))), where)
                        continue
                    status = self.get(address, port=self.site.ports[target.port]).status
                    if address in ERRORS_ON_PURPOSE:
                        self.assertEqual(status, ERRORS_ON_PURPOSE[address], where)
                    else:
                        self.assertIn(status, (200, 301), where)
                    followed += 1
        self.assertGreater(followed, 50)                # the pages were found and read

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
        deeper = self.get("/docs/more/")
        self.assertIn(b'<a href="../">../</a>', deeper.body)
        self.assertIn(b'<a href="deeper.txt">deeper.txt</a>', deeper.body)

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

    def test_upload_page(self):
        page = self.get("/upload.html").text()
        form = re.search(r'<form method="post" action="([^"]+)" enctype="multipart/form-data">', page)
        field = re.search(r'<input type="file" name="([^"]+)"', page)
        self.assertTrue(form and field, "upload.html has no form that sends a file")
        body, content_type = multipart([(field.group(1), "from the page.txt", b"sent by the form", "text/plain")])
        created = self.request("POST", form.group(1), [("Content-Type", content_type)], body)
        self.assertEqual(created.status, 201)
        # What upload.js does: it reads the listing of the store and sends DELETE to a file of it.
        store = re.search(r'const store = "([^"]+)";', self.get("/upload.js").text())
        self.assertTrue(store, "upload.js does not say which directory it lists")
        self.assertIn('<script src="/upload.js"></script>', page)
        links = re.findall(r'<a href="([^"]+)">', self.get(store.group(1)).text())
        self.assertIn("from%20the%20page.txt", links)
        address = store.group(1) + "from%20the%20page.txt"
        self.assertEqual(self.get(address).body, b"sent by the form")
        self.assertEqual(self.request("DELETE", address).status, 204)
        self.assertEqual(self.get(address).status, 404)

    def test_forms_of_the_cgi_page(self):
        page = self.get("/cgi.html").text()
        forms = re.findall(r'<form method="(\w+)" action="([^"]+)">(.*?)</form>', page, re.DOTALL)
        self.assertEqual([form[:2] for form in forms], [("get", "/cgi-bin/hello.py"), ("post", "/cgi-bin/form.py"),
                                                        ("get", "/cgi-bin/hello.pl")])
        for method, action, inside in forms:
            names = re.findall(r'<input type="text" name="([^"]+)"', inside)
            self.assertTrue(names, action)
            fields = "&".join("%s=the+%s+field" % (name, name) for name in names)
            if method == "get":
                self.assertIn(b"<h1>Hello, the name field!</h1>", self.get(action + "?" + fields).body)
                continue
            answer = self.request("POST", action, [("Content-Type", "application/x-www-form-urlencoded")],
                                  fields.encode())
            for name in names:
                self.assertIn(("<li>%s = the %s field</li>" % (name, name)).encode(), answer.body)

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

    def test_same_address_gives_the_file_of_each_site(self):
        for address in ("/style.css", "/favicon.ico"):
            of_main = self.get(address).body
            by_port = self.get(address, port=self.site.ports[8081]).body
            by_name = self.request("GET", address, [("Host", "example.com")]).body
            self.assertEqual(of_main, self.site.read("www/main" + address))
            self.assertEqual(by_port, self.site.read("www/second" + address))
            self.assertEqual(by_name, by_port)
            self.assertNotEqual(of_main, by_port)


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
    """What is handed in, read from the repository itself: these tests need no server."""

    def configurations(self):
        return sorted(glob.glob(os.path.join(harness.REPO_ROOT, "config", "*.conf")))

    def read(self, relative):
        with open(os.path.join(harness.REPO_ROOT, relative), "rb") as stream:
            return stream.read()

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

    def test_stylesheets_need_no_other_file(self):
        for directory in ("main", "second"):
            sheet = self.read("www/%s/style.css" % directory).decode("utf-8")
            self.assertNotIn("url(", sheet)
            self.assertNotIn("@import", sheet)

    def test_pictures_are_whole(self):
        logo = self.read("www/main/images/logo.png")
        self.assertEqual(logo[:8], b"\x89PNG\r\n\x1a\n")
        position, chunks = 8, []
        while position < len(logo):
            length, kind = struct.unpack(">I4s", logo[position:position + 8])
            data = logo[position + 8:position + 8 + length]
            checksum = struct.unpack(">I", logo[position + 8 + length:position + 12 + length])[0]
            self.assertEqual(zlib.crc32(kind + data) & 0xffffffff, checksum, kind)
            chunks.append((kind, data))
            position += 12 + length
        self.assertEqual([kind for kind, data in chunks], [b"IHDR", b"IDAT", b"IEND"])
        width, height, depth, colour = struct.unpack(">IIBB", chunks[0][1][:10])
        self.assertEqual((width, height, depth, colour), (128, 128, 8, 6))            # 6: with transparency
        self.assertEqual(len(zlib.decompress(chunks[1][1])), height * (1 + width * 4))

        for directory in ("main", "second"):
            icon = self.read("www/%s/favicon.ico" % directory)
            reserved, kind, count = struct.unpack("<HHH", icon[:6])
            self.assertEqual((reserved, kind), (0, 1), directory)
            self.assertGreaterEqual(count, 1, directory)
            for index in range(count):
                entry = icon[6 + 16 * index:22 + 16 * index]
                width, height, _, _, _, bits, size, offset = struct.unpack("<BBBBHHII", entry)
                self.assertLessEqual(offset + size, len(icon), directory)
                header, inner_width, inner_height = struct.unpack("<Iii", icon[offset:offset + 12])
                self.assertEqual((header, inner_width, inner_height, bits), (40, width, 2 * height, 32), directory)

    def test_every_bad_configuration_says_what_it_expects(self):
        for path in sorted(glob.glob(os.path.join(harness.REPO_ROOT, "config", "bad", "*.conf"))):
            with open(path) as stream:
                self.assertTrue(stream.readline().startswith("# Expected: "), path)


if __name__ == "__main__":
    unittest.main()
