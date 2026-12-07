"""The configurations and the demo site that are handed in: what the evaluation looks at.

Every shipped configuration is started as it is (only its ports are replaced by free ones),
in a copy of `config/` and `www/`, so that nothing is written into the repository.

    python3 -m unittest discover -s tests/e2e -p test_demo.py -v
"""
import glob
import json
import os
import re
import shutil
import struct
import tempfile
import time
import unittest
import zlib
from urllib.parse import urlencode, urljoin, urlsplit

import harness
from harness import Connection, Server, build_request, chunked, multipart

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


class Visitor(object):
    """What a browser does with cookies: it keeps what Set-Cookie gives and sends it back."""

    def __init__(self, case):
        self.case = case
        self.cookies = {}

    def request(self, method, target, form=None):
        headers = []
        if self.cookies:
            headers.append(("Cookie", "; ".join("%s=%s" % pair for pair in sorted(self.cookies.items()))))
        body = None
        if form is not None:
            headers.append(("Content-Type", "application/x-www-form-urlencoded"))
            body = urlencode(form).encode("ascii")
        response = self.case.request(method, target, headers, body)
        for line in response.all("Set-Cookie"):
            pair, _, attributes = line.partition(";")
            name, _, value = pair.partition("=")
            if "Max-Age=0" in attributes:
                self.cookies.pop(name, None)
            else:
                self.cookies[name] = value
        return response

    def get(self, target):
        return self.request("GET", target)

    def post(self, target, form):
        """Sends a form and goes where the answer leads, as a browser does after a 303."""
        answer = self.request("POST", target, form)
        self.case.assertEqual((answer.status, answer.body), (303, b""), "%s %r" % (target, form))
        return answer, self.get(answer.header("Location"))


class BonusExamples(DemoCase):
    """The examples of the bonus part: a cookie, a session, and a second kind of script."""

    config = "default.conf"
    SESSION = "/cgi-bin/session.py"
    COOKIE = "/cgi-bin/cookie.py"
    PERL = "/cgi-bin/hello.pl"

    def store(self, *names):
        """Where session.py keeps the sessions: next to the sites, in none of them."""
        return self.site.path("www", "sessions", *names)

    def kept(self, session_id):
        with open(self.store(session_id)) as stream:
            return json.load(stream)

    def keep(self, name, content, age=0):
        with open(self.store(name), "w") as stream:
            stream.write(content)
        moment = time.time() - age
        os.utime(self.store(name), (moment, moment))

    def shown(self, page, element):
        """What a page of a script shows in the element with this id."""
        found = re.search(r'<(\w+) id="%s">(.*?)</\1>' % element, page.text(), re.DOTALL)
        self.assertTrue(found, "no element with the id %s in %r" % (element, page.text()))
        return found.group(2)

    def assert_new_session(self, visitor, page, refused):
        self.assertEqual(page.status, 200, refused)
        self.assertRegex(visitor.cookies["SESSIONID"], r"^[0-9a-f]{32}$", refused)
        self.assertNotEqual(visitor.cookies["SESSIONID"], refused)
        self.assertEqual(self.shown(page, "visits"), "Visit 1 of this session.", refused)
        self.assertEqual(self.shown(page, "who"), "No name yet.", refused)

    # --- a session -------------------------------------------------------------------

    def test_first_visit_starts_a_session(self):
        visitor = Visitor(self)
        page = visitor.get(self.SESSION)
        self.assertEqual(page.status, 200)
        self.assertEqual(page.header("Content-Type"), "text/html; charset=utf-8")
        self.assertEqual(len(page.all("Set-Cookie")), 1)
        self.assertRegex(page.header("Set-Cookie"), r"^SESSIONID=[0-9a-f]{32}; Path=/; HttpOnly; SameSite=Lax$")
        session_id = visitor.cookies["SESSIONID"]
        self.assertEqual(self.shown(page, "visits"), "Visit 1 of this session.")
        self.assertEqual(self.shown(page, "who"), "No name yet.")
        self.assertEqual(self.kept(session_id), {"visits": 1, "name": ""})
        # The page shows where the session is kept, with the beginning of the id only.
        self.assertIn(("www/sessions/%s..." % session_id[:8]).encode(), page.body)
        self.assertNotIn(session_id.encode(), page.body)
        # What is kept is for the server alone.
        self.assertEqual(os.stat(self.store()).st_mode & 0o077, 0)
        self.assertEqual(os.stat(self.store(session_id)).st_mode & 0o077, 0)

    def test_visits_are_counted_for_each_visitor(self):
        first, second = Visitor(self), Visitor(self)
        first.get(self.SESSION)
        for visit in (2, 3):
            page = first.get(self.SESSION)
            self.assertEqual(page.all("Set-Cookie"), [])                # the session goes on: no new id
            self.assertEqual(self.shown(page, "visits"), "Visit %d of this session." % visit)
        self.assertEqual(self.shown(second.get(self.SESSION), "visits"), "Visit 1 of this session.")
        self.assertNotEqual(first.cookies["SESSIONID"], second.cookies["SESSIONID"])
        self.assertEqual(self.shown(first.get(self.SESSION), "visits"), "Visit 4 of this session.")
        self.assertEqual(self.kept(first.cookies["SESSIONID"])["visits"], 4)
        self.assertEqual(self.kept(second.cookies["SESSIONID"])["visits"], 1)

    def test_head_counts_as_a_visit(self):
        visitor = Visitor(self)
        head = visitor.request("HEAD", self.SESSION)
        self.assertEqual((head.status, head.body), (200, b""))
        self.assertIn("SESSIONID", visitor.cookies)                     # the headers of a HEAD are the ones of a GET
        self.assertEqual(self.shown(visitor.get(self.SESSION), "visits"), "Visit 2 of this session.")

    def test_name_is_kept_on_the_server(self):
        visitor, other = Visitor(self), Visitor(self)
        visitor.get(self.SESSION)
        other.get(self.SESSION)
        session_id = visitor.cookies["SESSIONID"]
        answer, page = visitor.post(self.SESSION, {"name": 'Ali <b>Veli</b> & "co"'})
        self.assertEqual(answer.header("Location"), self.SESSION)
        self.assertEqual(answer.all("Set-Cookie"), [])
        self.assertEqual(self.shown(page, "who"), "Hello, Ali &lt;b&gt;Veli&lt;/b&gt; &amp; &quot;co&quot;!")
        self.assertIn(b'name="name" value="Ali &lt;b&gt;Veli&lt;/b&gt; &amp; &quot;co&quot;">', page.body)
        self.assertEqual(self.shown(page, "visits"), "Visit 2 of this session.")
        self.assertEqual(visitor.cookies, {"SESSIONID": session_id})    # the id is all that travels
        self.assertEqual(self.kept(session_id), {"visits": 2, "name": 'Ali <b>Veli</b> & "co"'})
        self.assertEqual(self.shown(other.get(self.SESSION), "who"), "No name yet.")

        answer, page = visitor.post(self.SESSION, {"name": "\u00c7a\u011fr\u0131 \u00d6zt\u00fcrk"})
        self.assertEqual(self.shown(page, "who"), "Hello, \u00c7a\u011fr\u0131 \u00d6zt\u00fcrk!")
        visitor.post(self.SESSION, {"name": "x" * 100})
        self.assertEqual(self.kept(session_id)["name"], "x" * 40)       # a name has a largest length
        answer, page = visitor.post(self.SESSION, {"name": ""})
        self.assertEqual(self.shown(page, "who"), "No name yet.")
        self.assertEqual(visitor.cookies, {"SESSIONID": session_id})

    def test_form_before_any_visit_starts_a_session_too(self):
        visitor = Visitor(self)
        answer, page = visitor.post(self.SESSION, {"name": "Early"})
        self.assertEqual(len(answer.all("Set-Cookie")), 1)
        self.assertEqual(self.shown(page, "who"), "Hello, Early!")
        self.assertEqual(self.shown(page, "visits"), "Visit 1 of this session.")
        self.assertEqual(page.all("Set-Cookie"), [])

    def test_end_of_a_session(self):
        visitor = Visitor(self)
        visitor.get(self.SESSION)
        visitor.post(self.SESSION, {"name": "Ali"})
        ended = visitor.cookies["SESSIONID"]
        self.assertTrue(os.path.isfile(self.store(ended)))
        answer = visitor.request("POST", self.SESSION, {"end": "1"})
        self.assertEqual((answer.status, answer.header("Location")), (303, self.SESSION))
        self.assertEqual(answer.all("Set-Cookie"), ["SESSIONID=; Path=/; Max-Age=0"])
        self.assertEqual(visitor.cookies, {})                           # the browser forgets the id
        self.assertFalse(os.path.exists(self.store(ended)))             # and the server what it kept
        self.assert_new_session(visitor, visitor.get(self.SESSION), ended)
        # The id that ended is worth nothing, even to a client that still sends it.
        late = Visitor(self)
        late.cookies["SESSIONID"] = ended
        self.assert_new_session(late, late.get(self.SESSION), ended)
        # Ending a session that never was is no error.
        nobody = Visitor(self)
        answer = nobody.request("POST", self.SESSION, {"end": "1"})
        self.assertEqual((answer.status, answer.all("Set-Cookie")), (303, ["SESSIONID=; Path=/; Max-Age=0"]))

    def test_ids_the_server_did_not_give_are_not_used(self):
        Visitor(self).get(self.SESSION)                                 # the store is there
        planted = {"visits": 41, "name": "planted"}
        with open(self.site.path("www", "planted"), "w") as stream:     # next to the store, not in it
            json.dump(planted, stream)
        self.keep("planted", json.dumps(planted))                       # in the store, under a name no id has
        self.keep("b" * 32, "[1, 2]")                                   # the name of an id, not the content
        self.keep("c" * 32, '{"visits": "many", "name": 7}')
        self.keep("d" * 32, "")
        forged = ["../planted", "../../www/planted", "planted", "0" * 32, "A" * 32, "a" * 31, "a" * 33,
                  "b" * 32, "c" * 32, "d" * 32, "x", ".", "..", "/etc/passwd", "%2e%2e/planted", "a" * 32 + "/"]
        for refused in forged:
            visitor = Visitor(self)
            visitor.cookies["SESSIONID"] = refused
            self.assert_new_session(visitor, visitor.get(self.SESSION), refused)
        with Connection(self.port) as connection:                       # and an id that is no value at all
            page = connection.request("GET", self.SESSION, [("Cookie", "SESSIONID")])
        self.assertEqual(self.shown(page, "visits"), "Visit 1 of this session.")
        with open(self.site.path("www", "planted")) as stream:
            self.assertEqual(json.load(stream), planted)                # nothing outside the store was touched
        with open(self.store("planted")) as stream:
            self.assertEqual(json.load(stream), planted)
        for name in os.listdir(self.store()):                           # and nothing odd was left in it
            self.assertTrue(name == "planted" or re.match(r"^[0-9a-f]{32}$", name), name)

    def test_session_nobody_asked_for_ends(self):
        visitor = Visitor(self)
        visitor.get(self.SESSION)
        visitor.post(self.SESSION, {"name": "Ali"})
        old = visitor.cookies["SESSIONID"]
        two_days = 2 * 24 * 3600
        os.utime(self.store(old), (time.time() - two_days, time.time() - two_days))
        self.keep("tmpleftover", "half a file", age=two_days)
        self.keep("e" * 32, '{"visits": 5, "name": "still here"}', age=60)
        self.assert_new_session(visitor, visitor.get(self.SESSION), old)
        # Starting a session removes what is too old, and nothing else.
        self.assertFalse(os.path.exists(self.store(old)))
        self.assertFalse(os.path.exists(self.store("tmpleftover")))
        recent = Visitor(self)
        recent.cookies["SESSIONID"] = "e" * 32
        page = recent.get(self.SESSION)
        self.assertEqual(self.shown(page, "who"), "Hello, still here!")
        self.assertEqual(self.shown(page, "visits"), "Visit 6 of this session.")

    def test_sessions_are_not_served(self):
        visitor = Visitor(self)
        visitor.get(self.SESSION)
        session_id = visitor.cookies["SESSIONID"]
        self.assertTrue(os.path.isfile(self.store(session_id)))
        for port in sorted(self.site.ports.values()):
            for target in ("/sessions/", "/sessions/" + session_id, "/../sessions/" + session_id,
                           "/cgi-bin/../../sessions/" + session_id, "/kapouet/../sessions/" + session_id,
                           "/cgi-bin/%2e%2e/%2e%2e/sessions/" + session_id, "/uploads/../../sessions/" + session_id):
                with Connection(port) as connection:
                    self.assertIn(connection.request("GET", target).status, (400, 404), target)

    def test_session_of_many_requests_at_once(self):
        # A browser asks for several things at the same time, with the same cookie.
        visitor = Visitor(self)
        visitor.get(self.SESSION)
        cookie = [("Cookie", "SESSIONID=" + visitor.cookies["SESSIONID"])]
        connections = [Connection(self.port, timeout=15.0) for _ in range(12)]
        try:
            for connection in connections:
                connection.send(build_request("GET", self.SESSION, cookie))
            answers = [connection.read_response() for connection in connections]
        finally:
            for connection in connections:
                connection.close()
        self.assertEqual([answer.status for answer in answers], [200] * 12)
        self.assertEqual([answer.all("Set-Cookie") for answer in answers], [[]] * 12)
        self.assertTrue(2 <= self.kept(visitor.cookies["SESSIONID"])["visits"] <= 13)
        self.assertEqual([name for name in os.listdir(self.store()) if name.startswith("tmp")], [])

    # --- a cookie --------------------------------------------------------------------

    def test_language_cookie(self):
        visitor = Visitor(self)
        page = visitor.get(self.COOKIE)
        self.assertEqual(page.status, 200)
        self.assertEqual(page.header("Content-Type"), "text/html; charset=utf-8")
        self.assertEqual(page.all("Set-Cookie"), [])                    # looking at the page sets nothing
        self.assertEqual(self.shown(page, "greeting"), "Hello!")
        self.assertIn("had no <code>lang</code> cookie", self.shown(page, "received"))

        answer, page = visitor.post(self.COOKIE, {"lang": "tr"})
        self.assertEqual(answer.header("Location"), self.COOKIE)
        self.assertEqual(answer.all("Set-Cookie"), ["lang=tr; Path=/; Max-Age=3600; SameSite=Lax"])
        self.assertEqual(self.shown(page, "greeting"), "Merhaba!")
        self.assertIn("<code>lang=tr</code>", self.shown(page, "received"))
        self.assertEqual(self.shown(visitor.get(self.COOKIE), "greeting"), "Merhaba!")     # on every later request
        answer, page = visitor.post(self.COOKIE, {"lang": "fr"})
        self.assertEqual(self.shown(page, "greeting"), "Bonjour!")

        answer, page = visitor.post(self.COOKIE, {"lang": "klingon"})   # not a language of the page
        self.assertEqual(answer.all("Set-Cookie"), [])
        self.assertEqual(self.shown(page, "greeting"), "Bonjour!")
        answer, page = visitor.post(self.COOKIE, {})
        self.assertEqual(answer.all("Set-Cookie"), [])

        answer, page = visitor.post(self.COOKIE, {"forget": "1"})
        self.assertEqual(answer.all("Set-Cookie"), ["lang=; Path=/; Max-Age=0"])
        self.assertEqual(visitor.cookies, {})
        self.assertEqual(self.shown(page, "greeting"), "Hello!")

    def test_cookie_a_client_made_up(self):
        visitor = Visitor(self)
        visitor.cookies["lang"] = "<script>alert(1)</script>"
        page = visitor.get(self.COOKIE)
        self.assertEqual(self.shown(page, "greeting"), "Hello!")
        self.assertNotIn(b"<script>", page.body)
        self.assertIn(b"<code>lang=&lt;script&gt;alert(1)&lt;/script&gt;</code>", page.body)

    def test_each_script_finds_its_own_cookie(self):
        visitor = Visitor(self)
        visitor.get(self.SESSION)
        visitor.post(self.COOKIE, {"lang": "tr"})
        self.assertEqual(sorted(visitor.cookies), ["SESSIONID", "lang"])
        self.assertEqual(self.shown(visitor.get(self.SESSION), "visits"), "Visit 2 of this session.")
        page = visitor.get(self.COOKIE)
        self.assertEqual(self.shown(page, "greeting"), "Merhaba!")
        self.assertNotIn(visitor.cookies["SESSIONID"].encode(), page.body)      # not its cookie: not shown
        # Other cookies around it, and the spaces a client may leave out or add.
        crowded = [("Cookie", "a=1;lang=fr;  b=2; =odd; alone; SESSIONID=%s" % visitor.cookies["SESSIONID"])]
        self.assertEqual(self.shown(self.get(self.COOKIE, headers=crowded), "greeting"), "Bonjour!")
        self.assertEqual(self.shown(self.get(self.SESSION, headers=crowded), "visits"), "Visit 3 of this session.")

    def test_bytes_that_are_no_text_in_a_cookie(self):
        # Whatever the server lets through, a script answers: never a 502.
        for script, element in ((self.COOKIE, "greeting"), (self.SESSION, "visits")):
            with Connection(self.port) as connection:
                answer = connection.request("GET", script, [("Cookie", "lang=\xff\xfe; SESSIONID=\xc3\x28\x80")])
            self.assertEqual(answer.status, 200, script)
            self.assertTrue(self.shown(answer, element), script)

    # --- a second interpreter --------------------------------------------------------

    def test_perl_script(self):
        page = self.get(self.PERL + "?name=Evaluator")
        self.assertEqual(page.status, 200)
        self.assertEqual(page.header("Content-Type"), "text/html; charset=utf-8")
        self.assertIn(b"<h1>Hello, Evaluator!</h1>", page.body)
        self.assertRegex(self.shown(page, "interpreter"), r"^Written by <code>perl</code> 5\.\d+\.\d+\.$")
        self.assertNotIn(b"use strict", page.body)                      # run, not sent
        self.assertIn(b"<h1>Hello, world!</h1>", self.get(self.PERL).body)
        self.assertIn(b"<h1>Hello, world!</h1>", self.get(self.PERL + "?name=").body)
        self.assertIn(b"<h1>Hello, a b c!</h1>", self.get(self.PERL + "?x=1&name=a+b%20c&name=second").body)
        self.assertIn(b"<h1>Hello, &lt;b&gt;&amp;&quot;&#x27;!</h1>", self.get(self.PERL + "?name=%3Cb%3E%26%22%27").body)
        self.assertIn("<h1>Hello, \u00c7a\u011fr\u0131!</h1>".encode("utf-8"),
                      self.get(self.PERL + "?name=%C3%87a%C4%9Fr%C4%B1").body)

    def test_perl_script_reads_a_body(self):
        form = [("Content-Type", "application/x-www-form-urlencoded")]
        posted = self.request("POST", self.PERL, form, b"name=in+the+body")
        self.assertIn(b"<h1>Hello, in the body!</h1>", posted.body)
        in_chunks = self.request("POST", self.PERL, form + [("Transfer-Encoding", "chunked")],
                                 chunked(b"name=sent+in+chunks", [5]))
        self.assertIn(b"<h1>Hello, sent in chunks!</h1>", in_chunks.body)
        self.assertIn(b"<h1>Hello, world!</h1>", self.request("POST", self.PERL, form, b"").body)
        head = self.request("HEAD", self.PERL + "?name=x")
        self.assertEqual((head.status, head.body), (200, b""))
        self.assertEqual(head.header("Content-Length"), str(len(self.get(self.PERL + "?name=x").body)))

    def test_both_interpreters_give_the_same_greeting(self):
        for query in ("", "?name=Ali", "?name=a+b%20c", "?name=%3Cb%3E%26%22%27", "?x=1&name=first&name=second",
                      "?name=", "?name=%C3%87a%C4%9Fr%C4%B1", "?other=1"):
            lines = [re.findall(r"<h1>.*</h1>|<p>Query: .*</p>", self.get(script + query).text())
                     for script in ("/cgi-bin/hello.py", self.PERL)]
            self.assertEqual(len(lines[0]), 2, query)
            self.assertEqual(lines[0], lines[1], query)

    def test_everything_a_page_of_a_script_refers_to_is_there(self):
        for script in (self.SESSION, self.COOKIE, self.PERL):
            references = re.findall(r'\b(?:href|src|action)="([^"]*)"', self.get(script).text())
            self.assertGreaterEqual(len(references), 2, script)
            for reference in references:
                self.assertTrue(reference.startswith("/"), "%s in %s" % (reference, script))
                self.assertEqual(self.get(reference).status, 200, "%s in %s" % (reference, script))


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

    def test_both_interpreters(self):
        self.assertIn(b"<h1>Hello, here!</h1>", self.get("/cgi-bin/hello.py?name=here").body)
        self.assertIn(b"<h1>Hello, here!</h1>", self.get("/cgi-bin/hello.pl?name=here").body)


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

    def test_both_interpreters(self):
        self.assertIn(b"<h1>Hello, here!</h1>", self.get("/cgi-bin/hello.py?name=here").body)
        self.assertIn(b"<h1>Hello, here!</h1>", self.get("/cgi-bin/hello.pl?name=here").body)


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

    def test_every_script_has_its_interpreter(self):
        # The scripts of the site and the "cgi" lines of every configuration name the same endings.
        directory = os.path.join(harness.REPO_ROOT, "www", "main", "cgi-bin")
        endings = set(os.path.splitext(name)[1] for name in os.listdir(directory)
                      if os.path.isfile(os.path.join(directory, name)) and not name.startswith("."))
        self.assertEqual(endings - set([".txt"]), set(SCRIPTS))
        for path in self.configurations():
            with open(path) as stream:
                text = re.sub(r"#.*", "", stream.read())
            self.assertEqual(sorted(re.findall(r"\bcgi\s+(\S+)\s+\S+;", text)), sorted(SCRIPTS), path)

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
