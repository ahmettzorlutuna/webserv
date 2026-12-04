"""Plain HTTP against the real server: files and directories, methods, versions, virtual
hosts, error pages, the limits of the request line and of the headers.

    python3 -m unittest discover -s tests/e2e -p test_http.py -v
"""
import os
import unittest

import harness
from harness import WebservTestCase, build_request

NOT_ROOT = unittest.skipIf(os.geteuid() == 0, "root can read every file")

# The page the server makes itself when the location has no error_page for a status.
DEFAULT_PAGE = ("<html>\n<head><title>%s</title></head>\n<body>\n<center><h1>%s</h1></center>\n"
                "<hr><center>webserv/1.0</center>\n</body>\n</html>\n")


def default_page(title):
    return (DEFAULT_PAGE % (title, title)).encode("ascii")


class StaticFiles(WebservTestCase):
    """GET and HEAD of files: the bytes, the type, the length."""

    @classmethod
    def build_site(cls, site):
        cls.binary = bytes(bytearray(range(256))) * 4096            # 1 MiB, every byte value
        site.write("www/main/data.bin", cls.binary)
        site.write("www/main/photo.PNG", b"\x89PNG not really")
        site.write("www/main/archive.tar.gz", b"gz")
        site.write("www/main/README", "no extension\n")
        site.write("www/main/.hidden", "a file whose name starts with a dot\n")
        site.write("www/main/a b#c?d&e.txt", "odd name\n")
        site.write(u"www/main/t\u00fcrk\u00e7e.txt", "utf-8 name\n")
        site.write("www/main/secret.txt", "nobody may read this\n", mode=0o000)

    def test_index_of_the_site(self):
        response = self.get("/")
        self.assert_status(response, 200)
        self.assertEqual(response.body, self.site.read("www/main/index.html"))
        self.assertEqual(response.header("Content-Type"), "text/html")
        self.assertEqual(response.header("Connection"), "keep-alive")
        self.assertEqual(response.reason, "OK")

    def test_content_types(self):
        expected = {
            "/probe.txt": "text/plain",
            "/style.css": "text/css",
            "/about.html": "text/html",
            "/photo.PNG": "image/png",                          # the letter case does not matter
            "/archive.tar.gz": "application/octet-stream",      # the last extension counts
            "/README": "application/octet-stream",
            "/data.bin": "application/octet-stream",
        }
        for target in sorted(expected):
            response = self.get(target)
            self.assert_status(response, 200)
            self.assertEqual(response.header("Content-Type"), expected[target], target)

    def test_empty_file(self):
        response = self.get("/empty.html")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"")
        self.assertEqual(response.header("Content-Length"), "0")

    def test_binary_file_comes_back_byte_for_byte(self):
        response = self.get("/data.bin", timeout=20)
        self.assert_status(response, 200)
        self.assertEqual(len(response.body), len(self.binary))
        self.assertTrue(response.body == self.binary, "the bytes of the file changed on the way")

    def test_query_string_does_not_change_the_file(self):
        self.assertEqual(self.get("/probe.txt?x=1&y=%20").body, b"alive\n")
        self.assertEqual(self.get("/probe.txt?").body, b"alive\n")
        self.assertEqual(self.get("/probe.txt??a=/../..").body, b"alive\n")

    def test_names_that_need_escapes(self):
        self.assertEqual(self.get("/a%20b%23c%3Fd%26e.txt").body, b"odd name\n")
        self.assertEqual(self.get("/t%C3%BCrk%C3%A7e.txt").body, b"utf-8 name\n")
        self.assertEqual(self.get("/%70robe.txt").body, b"alive\n")         # an escaped letter
        # Without the escapes "#" and "?" end the path: another file, which does not exist.
        self.assert_status(self.get("/a%20b?c"), 404)

    def test_hidden_file_is_served_when_asked_for(self):
        self.assert_status(self.get("/.hidden"), 200)

    def test_head_is_get_without_the_body(self):
        for target in ("/", "/probe.txt", "/data.bin", "/empty.html"):
            got = self.get(target, timeout=20)
            head = self.request("HEAD", target)
            self.assert_status(head, 200)
            self.assertEqual(head.body, b"")
            self.assertEqual(head.header("Content-Length"), str(len(got.body)), target)
            self.assertEqual(head.header("Content-Type"), got.header("Content-Type"), target)

    def test_head_sends_no_body_bytes(self):
        # Nothing may follow the headers: the next answer on the connection would be read wrong.
        connection = self.connect()
        connection.send(build_request("HEAD", "/probe.txt") + build_request("GET", "/probe.txt"))
        first = connection.read_response("HEAD")
        second = connection.read_response("GET")
        self.assert_status(first, 200)
        self.assert_status(second, 200)
        self.assertEqual(second.body, b"alive\n")

    def test_missing_file(self):
        for target in ("/nope", "/nope.txt", "/docs/nope/deeper", "/probe.txt/", "/probe.txt/x"):
            response = self.get(target)
            self.assert_status(response, 404)
            self.assertEqual(response.body, self.site.read("www/main/errors/404.html"), target)
            self.assertEqual(response.header("Content-Type"), "text/html")
            self.assertEqual(response.header("Connection"), "keep-alive")

    @NOT_ROOT
    def test_file_that_cannot_be_read(self):
        response = self.get("/secret.txt")
        self.assert_status(response, 403)
        self.assertEqual(response.body, default_page("403 Forbidden"))
        self.assertNotIn(b"nobody may read", response.body)

    def test_same_file_many_times_on_one_connection(self):
        connection = self.connect()
        for _ in range(200):
            response = connection.request("GET", "/probe.txt")
            self.assertEqual((response.status, response.body), (200, b"alive\n"))


class Directories(WebservTestCase):
    """A directory: the redirect to its slash, the index file, the listing, or nothing."""

    @classmethod
    def build_site(cls, site):
        site.write("www/main/listing/.secret", "not in the listing\n")
        site.write("www/main/listing/<b>&\"q\".txt", "a name that must be escaped\n")
        site.write(u"www/main/listing/g\u00fcn.txt", "a name outside ASCII\n")
        site.write("www/main/listing/index.htm", "an index of another name\n")
        os.makedirs(site.path("www/main/listing/empty"))
        os.makedirs(site.path("www/main/index-is-a-directory/index.html"))
        os.makedirs(site.path("www/main/locked"))
        site.write("www/main/locked/index.html", "locked\n", mode=0o000)
        site.write("www/main/second-index/home.html", "the second index name\n")
        site.extra_locations = """\
    location /second-index {
        index missing.html home.html;
    }
    location /listing-off {
        alias ROOT/www/main/listing;
    }
    location /moved {
        return 302 http://example.com/elsewhere?x=1;
    }
    location /gone {
        return 308 /docs/;
    }
""".replace("ROOT", site.root)
        # A site whose root has no index file and is listed.
        cls.listed_port = harness.free_port()
        site.extra_servers = """\
server {
    listen HOST:PORT;
    root ROOT/www/main/listing;
    autoindex on;
}
""".replace("ROOT", site.root).replace("HOST", harness.HOST).replace("PORT", str(cls.listed_port))

    def test_directory_without_slash_is_redirected(self):
        response = self.get("/docs")
        self.assert_status(response, 301)
        self.assertEqual(response.header("Location"), "/docs/")
        self.assertEqual(response.body, default_page("301 Moved Permanently"))

    def test_redirect_keeps_the_query_and_the_escapes(self):
        self.assertEqual(self.get("/docs?a=1&b=%20").header("Location"), "/docs/?a=1&b=%20")
        self.assertEqual(self.get("/listing/s%75b").header("Location"), "/listing/s%75b/")

    def test_redirect_starts_with_one_slash(self):
        # A browser reads "//docs/" in a Location as the host "docs": it would leave the site.
        self.assertEqual(self.get("//docs").header("Location"), "/docs/")
        self.assertEqual(self.get("///docs?x=1").header("Location"), "/docs/?x=1")
        self.assertEqual(self.get("//listing//sub").header("Location"), "/listing//sub/")

    def test_index_file(self):
        response = self.get("/docs/")
        self.assert_status(response, 200)
        self.assertEqual(response.body, self.site.read("www/main/docs/index.html"))

    def test_second_index_name_is_tried(self):
        response = self.get("/second-index/")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"the second index name\n")

    def test_directory_without_index_is_not_found(self):
        # The 42 tester asks for 404 here (nginx would say 403).
        response = self.get("/no-index/")
        self.assert_status(response, 404)
        self.assertEqual(response.body, self.site.read("www/main/errors/404.html"))
        self.assert_status(self.get("/no-index"), 301)
        self.assert_status(self.get("/no-index/file.txt"), 200)

    def test_index_that_is_a_directory_does_not_count(self):
        self.assert_status(self.get("/index-is-a-directory/"), 404)

    @NOT_ROOT
    def test_index_that_cannot_be_read(self):
        self.assert_status(self.get("/locked/"), 403)

    def test_listing(self):
        response = self.get("/listing/sub/")
        self.assert_status(response, 200)
        self.assertEqual(response.header("Content-Type"), "text/html; charset=utf-8")
        page = response.text()
        self.assertIn("<title>Index of /listing/sub/</title>", page)
        self.assertIn('<a href="../">../</a>', page)
        self.assertIn('<a href="three.txt">three.txt</a>', page)

    def test_listing_is_sorted_escaped_and_without_hidden_files(self):
        # /listing has an index.htm, but the index of this site is index.html: the listing.
        page = self.get("/listing/").text()
        self.assertNotIn(".secret", page)
        self.assertIn('<a href="sub/">sub/</a>', page)
        self.assertIn('<a href="empty/">empty/</a>', page)
        self.assertIn('<a href="two%20words.txt">two words.txt</a>', page)
        self.assertIn('<a href="%3Cb%3E%26%22q%22.txt">&lt;b&gt;&amp;&quot;q&quot;.txt</a>', page)
        self.assertNotIn("<b>", page)
        names = [line.split('">')[1].split("</a>")[0] for line in page.splitlines() if "<a href" in line]
        self.assertEqual(names[0], "../")
        self.assertEqual(names[1:], sorted(names[1:]))

    def test_links_of_the_listing_lead_to_the_files(self):
        self.assertEqual(self.get("/listing/two%20words.txt").body, b"2\n")
        self.assertEqual(self.get("/listing/%3Cb%3E%26%22q%22.txt").body, b"a name that must be escaped\n")
        self.assertEqual(self.get("/listing/g%C3%BCn.txt").body, b"a name outside ASCII\n")

    def test_listing_says_which_encoding_its_names_are_in(self):
        # A name is written as the file system has it, in UTF-8. A browser that is not told
        # so guesses another encoding and shows two wrong letters for each letter outside ASCII.
        response = self.get("/listing/")
        self.assertEqual(response.header("Content-Type"), "text/html; charset=utf-8")
        self.assertIn(u'<a href="g%C3%BCn.txt">g\u00fcn.txt</a>'.encode("utf-8"), response.body)
        self.assertEqual(self.request("HEAD", "/listing/").header("Content-Type"), "text/html; charset=utf-8")

    def test_listing_of_an_empty_directory(self):
        response = self.get("/listing/empty/")
        self.assert_status(response, 200)
        self.assertEqual(response.text().count("<a href"), 1)       # only the parent

    def test_listing_of_the_root_has_no_parent_link(self):
        response = self.get("/", port=self.listed_port)
        self.assert_status(response, 200)
        page = response.text()
        self.assertIn("<title>Index of /</title>", page)
        self.assertNotIn("../", page)
        self.assertIn('<a href="one.txt">one.txt</a>', page)

    def test_same_directory_without_autoindex(self):
        self.assert_status(self.get("/listing-off/"), 404)
        self.assertEqual(self.get("/listing-off/one.txt").body, b"1\n")

    def test_return_redirects(self):
        response = self.get("/old-page")
        self.assert_status(response, 301)
        self.assertEqual(response.header("Location"), "/")
        self.assertEqual(response.body, default_page("301 Moved Permanently"))
        # Everything below the location is redirected too, whatever the method.
        self.assert_status(self.get("/old-page/anything?x=1"), 301)
        self.assert_status(self.request("POST", "/old-page", body=b"x"), 301)
        self.assert_status(self.request("DELETE", "/old-page"), 301)

        moved = self.get("/moved")
        self.assert_status(moved, 302)
        self.assertEqual(moved.header("Location"), "http://example.com/elsewhere?x=1")
        self.assertEqual(moved.reason, "Found")
        gone = self.get("/gone/x")
        self.assert_status(gone, 308)
        self.assertEqual(gone.header("Location"), "/docs/")

    def test_alias_of_the_subject(self):
        # "/kapouet" is rooted to another directory: /kapouet/pouic/toto/pouet -> .../pouic/toto/pouet
        response = self.get("/kapouet/pouic/toto/pouet")
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"the subject's example file\n")
        self.assert_status(self.get("/kapouet/pouic/toto"), 301)
        self.assert_status(self.get("/kapouet/nope"), 404)
        self.assert_status(self.get("/kapouetX"), 404)             # another name, not the alias
        self.assert_status(self.get("/kapouet/../probe.txt"), 200)  # resolved before the location


class Paths(WebservTestCase):
    """The path of the request is cleaned before it reaches the file system."""

    def test_dots_and_double_slashes(self):
        for target in ("/./probe.txt", "//probe.txt", "/docs/../probe.txt", "/docs/./../probe.txt",
                       "/docs//sub/..//../probe.txt", "/a/b/c/../../../probe.txt", "/%2e/probe.txt",
                       "/docs/%2E%2E/probe.txt"):
            response = self.get(target)
            self.assert_status(response, 200)
            self.assertEqual(response.body, b"alive\n", target)

    def test_climbing_above_the_root_is_refused(self):
        outside = ("/../probe.txt", "/..", "/../", "/docs/../../etc/passwd", "/../../../../etc/passwd",
                   "/%2e%2e/etc/passwd", "/docs/%2e%2e/%2e%2e/etc/passwd", "/..%2fetc%2fpasswd",
                   "/docs/..%2f..%2f..%2fetc/passwd", "/.%2e/x")
        for target in outside:
            response = self.get(target, check=False)
            self.assert_status(response, 400)
            self.assertNotIn(b"root:", response.body, target)

    def test_nothing_outside_the_site_is_served(self):
        self.site.write("www/outside.txt", "above the root of the site\n")
        for target in ("/../outside.txt", "/%2e%2e/outside.txt", "/docs/../../outside.txt",
                       "/kapouet/../../outside.txt", "/listing/..%2f..%2foutside.txt"):
            response = self.get(target, check=False)
            self.assertNotIn(b"above the root", response.body, target)
            self.assertIn(response.status, (400, 404), target)

    def test_broken_escapes(self):
        for target in ("/%", "/%2", "/%zz", "/probe%2", "/%00", "/probe.txt%00.html", "/%0a", "/%0d%0a",
                       "/%7f", "/a%1fb"):
            self.assert_status(self.get(target, check=False), 400)

    def test_escaped_slash_and_backslash(self):
        self.assertEqual(self.get("/docs%2fa.txt").body, b"file a\n")        # %2f is a slash
        self.assert_status(self.get("/docs\\a.txt"), 404)                     # a backslash is a letter

    def test_target_must_start_with_a_slash(self):
        for target in ("probe.txt", "*", "http://localhost/probe.txt", "localhost:80"):
            self.assertEqual(self.raw_status(build_request("GET", target)), 400, target)

    def test_long_path_within_the_limit(self):
        target = "/" + "a/../" * 1500 + "probe.txt"                 # 7510 bytes, resolves to /probe.txt
        self.assertEqual(self.get(target).body, b"alive\n")


class Methods(WebservTestCase):
    """Which methods a location answers, and what the others get."""

    def test_methods_a_location_does_not_allow(self):
        for method, body in (("POST", b"x"), ("DELETE", None)):
            response = self.request(method, "/", body=body)
            self.assert_status(response, 405)
            self.assertEqual(response.header("Allow"), "GET, HEAD")
            self.assertEqual(response.body, default_page("405 Method Not Allowed"))
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")   # nothing was deleted

    def test_head_has_to_be_listed(self):
        # "allow_methods GET" is GET alone, like the 42 tester wants: HEAD gets a 405.
        self.assert_status(self.get("/get-only/"), 200)
        response = self.request("HEAD", "/get-only/")
        self.assert_status(response, 405)
        self.assertEqual(response.header("Allow"), "GET")
        self.assertEqual(response.body, b"")
        self.assertEqual(response.header("Content-Length"), str(len(default_page("405 Method Not Allowed"))))

    def test_without_allow_methods_a_location_is_read_only(self):
        self.assert_status(self.get("/listing/one.txt"), 200)
        self.assert_status(self.request("HEAD", "/listing/one.txt"), 200)
        refused = self.request("POST", "/listing/one.txt", body=b"x")
        self.assert_status(refused, 405)
        self.assertEqual(refused.header("Allow"), "GET, HEAD")
        self.assert_status(self.request("DELETE", "/listing/one.txt"), 405)
        self.assertEqual(self.get("/listing/one.txt").body, b"1\n")

    def test_405_comes_before_404(self):
        self.assert_status(self.request("DELETE", "/nope"), 405)
        self.assert_status(self.request("POST", "/nope", body=b"x"), 405)

    def test_methods_the_server_does_not_know(self):
        for method in ("PUT", "PATCH", "OPTIONS", "TRACE", "CONNECT", "FOO", "GETT", "G"):
            response = self.request(method, "/", check=False)
            self.assert_status(response, 501)
            self.assertEqual(response.header("Connection"), "close")
            self.assertEqual(response.body, default_page("501 Not Implemented"))

    def test_method_names_are_case_sensitive(self):
        for method in ("get", "Get", "gET", "GET1", "G-T", "G_T"):
            self.assertEqual(self.raw_status(build_request(method, "/")), 400, method)

    def test_post_without_a_length_has_no_body(self):
        # No Content-Length and not chunked: there is no body, and the location decides like
        # for any other POST. `curl -X POST http://host/` sends exactly this (nginx: 405 too).
        answer = self.raw(b"POST / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 405 Method Not Allowed\r\n"), answer[:60])
        self.assertIn(b"\r\nAllow: GET, HEAD\r\n", answer)
        # Where POST is allowed it is an upload of nothing: an empty file.
        stored = self.raw(b"POST /uploads/no-length.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        self.assertTrue(stored.startswith(b"HTTP/1.1 201 Created\r\n"), stored[:60])
        self.assertEqual(self.site.read("www/main/uploads/no-length.txt"), b"")
        # What follows such a request on the connection is the next request, not a body.
        connection = self.connect()
        connection.send(b"POST / HTTP/1.1\r\nHost: localhost\r\n\r\n" + build_request("GET", "/probe.txt"))
        self.assert_status(connection.read_response(), 405)
        self.assertEqual(connection.read_response().body, b"alive\n")

    def test_get_with_a_body(self):
        # A body on a GET is read and ignored; the next request on the connection is intact.
        connection = self.connect()
        connection.send(build_request("GET", "/probe.txt", body=b"ignored body")
                        + build_request("GET", "/about.html"))
        self.assertEqual(connection.read_response().body, b"alive\n")
        self.assertEqual(connection.read_response().body, self.site.read("www/main/about.html"))


class Versions(WebservTestCase):
    """HTTP/1.1 and HTTP/1.0 are spoken; the answer is always HTTP/1.1."""

    def test_http_11_needs_a_host(self):
        self.assertEqual(self.raw_status(b"GET / HTTP/1.1\r\n\r\n"), 400)
        self.assertEqual(self.raw_status(b"GET / HTTP/1.1\r\nUser-Agent: x\r\n\r\n"), 400)

    def test_http_10_without_host(self):
        answer = self.raw(b"GET /probe.txt HTTP/1.0\r\n\r\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 200 OK\r\n"), answer[:80])
        self.assertIn(b"\r\nConnection: close\r\n", answer)
        self.assertTrue(answer.endswith(b"\r\n\r\nalive\n"))

    def test_http_10_keep_alive_on_request(self):
        connection = self.connect()
        for _ in range(3):
            response = connection.request("GET", "/probe.txt", [("Connection", "keep-alive")],
                                          version="HTTP/1.0", host=None)
            self.assert_status(response, 200)
            self.assertEqual(response.header("Connection"), "keep-alive")

    def test_other_versions(self):
        for version in ("HTTP/2.0", "HTTP/1.2", "HTTP/3.0", "HTTP/0.9"):
            response = self.request("GET", "/", version=version, check=False)
            self.assert_status(response, 505)
            self.assertEqual(response.body, default_page("505 HTTP Version Not Supported"))
            self.assertEqual(response.header("Connection"), "close")

    def test_versions_that_are_not_versions(self):
        for version in ("HTTP/1", "HTTP/1.", "HTTP/11", "HTTP/1.1.1", "http/1.1", "HTTPS/1.1", "HTTP/a.b",
                        "HTTP/1.1 ", "1.1", "HTTP/ 1.1"):
            self.assertEqual(self.raw_status(("GET / %s\r\nHost: x\r\n\r\n" % version).encode()), 400, version)

    def test_request_line_without_a_version(self):
        self.assertEqual(self.raw_status(b"GET /\r\nHost: x\r\n\r\n"), 400)
        self.assertEqual(self.raw_status(b"GET\r\nHost: x\r\n\r\n"), 400)
        self.assertEqual(self.raw_status(b"GET  / HTTP/1.1\r\nHost: x\r\n\r\n"), 400)      # two spaces
        self.assertEqual(self.raw_status(b"GET / HTTP/1.1 extra\r\nHost: x\r\n\r\n"), 400)
        self.assertEqual(self.raw_status(b" GET / HTTP/1.1\r\nHost: x\r\n\r\n"), 400)
        self.assertEqual(self.raw_status(b"GET\t/\tHTTP/1.1\r\nHost: x\r\n\r\n"), 400)


class Hosts(WebservTestCase):
    """The Host header chooses the server of the address; the first one is the default."""

    MAIN = b"main site"
    SECOND = b"second site"

    def site_for(self, host, port=None, **options):
        response = self.get("/", headers=[("Host", host)], port=port, **options)
        self.assert_status(response, 200)
        return self.MAIN if self.MAIN in response.body else (self.SECOND if self.SECOND in response.body else response.body)

    def test_name_of_the_server(self):
        self.assertEqual(self.site_for("localhost"), self.MAIN)
        self.assertEqual(self.site_for("example.com"), self.SECOND)

    def test_name_with_a_port_and_other_letter_case(self):
        self.assertEqual(self.site_for("example.com:%d" % self.port), self.SECOND)
        self.assertEqual(self.site_for("EXAMPLE.com"), self.SECOND)
        self.assertEqual(self.site_for("Example.COM:8080"), self.SECOND)
        self.assertEqual(self.site_for("LOCALHOST"), self.MAIN)

    def test_unknown_name_gets_the_first_server(self):
        for host in ("unknown.test", "example.com.evil.test", "xexample.com", "example", "127.0.0.1",
                     "[::1]:80", "a" * 300):
            self.assertEqual(self.site_for(host), self.MAIN, host)

    def test_other_port_is_another_site(self):
        self.assertEqual(self.site_for("localhost", port=self.site.second_port), self.SECOND)
        self.assertEqual(self.site_for("anything", port=self.site.second_port), self.SECOND)

    def test_error_page_belongs_to_the_server(self):
        custom = self.get("/nope", headers=[("Host", "localhost")])
        self.assertEqual(custom.body, self.site.read("www/main/errors/404.html"))
        plain = self.get("/nope", headers=[("Host", "example.com")])
        self.assert_status(plain, 404)
        self.assertEqual(plain.body, default_page("404 Not Found"))

    def test_two_host_headers(self):
        self.assertEqual(self.raw_status(b"GET / HTTP/1.1\r\nHost: localhost\r\nHost: example.com\r\n\r\n"), 400)

    def test_host_of_http_10(self):
        answer = self.raw(b"GET / HTTP/1.0\r\nHost: example.com\r\n\r\n")
        self.assertIn(self.SECOND, answer)

    def test_keep_alive_connection_may_change_the_host(self):
        connection = self.connect()
        first = connection.request("GET", "/", [("Host", "localhost")])
        second = connection.request("GET", "/", [("Host", "example.com")])
        third = connection.request("GET", "/", [("Host", "localhost")])
        self.assertIn(self.MAIN, first.body)
        self.assertIn(self.SECOND, second.body)
        self.assertIn(self.MAIN, third.body)


class Headers(WebservTestCase):
    """How header lines are read, and what the answers always carry."""

    def test_every_answer_has_the_same_fixed_headers(self):
        for method, target, body in (("GET", "/", None), ("GET", "/nope", None), ("HEAD", "/", None),
                                     ("DELETE", "/", None), ("GET", "/docs", None), ("GET", "/old-page", None),
                                     ("POST", "/", b"x")):
            response = self.request(method, target, body=body)      # checks the invariants
            self.assertEqual(response.header("Server"), "webserv/1.0")

    def test_header_names_are_case_insensitive(self):
        response = self.get("/", headers=[("hOsT", "example.com")], host=None)
        self.assertIn(b"second site", response.body)
        closing = self.get("/", headers=[("CONNECTION", "CLOSE")])
        self.assertEqual(closing.header("Connection"), "close")

    def test_spaces_around_a_value(self):
        answer = self.raw(b"GET / HTTP/1.1\r\nHost:   example.com  \t \r\nConnection:close\r\n\r\n")
        self.assertIn(b"second site", answer)

    def test_broken_header_lines(self):
        broken = (b"Host localhost", b"Host : localhost", b": localhost", b" Host: localhost",
                  b"Ho st: localhost", b"Host: local\x00host", b"X\x01: y", b"X: y\x7f")
        for line in broken:
            request = b"GET / HTTP/1.1\r\n" + line + b"\r\nHost: localhost\r\n\r\n"
            status = self.raw_status(request)
            self.assertEqual(status, 400, line)

    def test_folded_header_line_is_refused(self):
        request = b"GET / HTTP/1.1\r\nHost: localhost\r\nX-Long: a\r\n b\r\n\r\n"
        self.assertEqual(self.raw_status(request), 400)

    def test_line_feed_alone_ends_a_line(self):
        answer = self.raw(b"GET /probe.txt HTTP/1.1\nHost: localhost\nConnection: close\n\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 200 OK\r\n"), answer[:60])
        self.assertTrue(answer.endswith(b"alive\n"))

    def test_blank_lines_before_a_request(self):
        answer = self.raw(b"\r\n\r\nGET /probe.txt HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 200 OK\r\n"), answer[:60])
        self.assertEqual(self.raw_status(b"\r\n" * 9 + b"GET / HTTP/1.1\r\nHost: x\r\n\r\n"), 400)

    def test_repeated_header_is_joined(self):
        # Two lines of the same name are one list: "close" in either of them closes.
        response = self.get("/", headers=[("X-A", "1"), ("X-A", "2"), ("Connection", "close")])
        self.assertEqual(response.header("Connection"), "close")

    def test_content_length_that_is_no_number(self):
        for value in (b"-1", b"abc", b"1 2", b"0x10", b"+5", b"1.0", b"", b"99999999999999999999999999"):
            request = b"POST /uploads/x HTTP/1.1\r\nHost: localhost\r\nContent-Length: " + value + b"\r\n\r\n"
            self.assertEqual(self.raw_status(request), 400, value)

    def test_two_content_lengths(self):
        request = b"POST /uploads/x HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx"
        self.assertEqual(self.raw_status(request), 400)


class Limits(WebservTestCase):
    """The request line and the headers have a size limit; the answers say which one was passed."""

    REQUEST_LINE = 8192         # bytes of the request line, without its line end
    HEADER_BYTES = 32768
    HEADER_COUNT = 100

    def request_line_of(self, size):
        """`GET /aaa...?... HTTP/1.1`, exactly `size` bytes long."""
        fixed = len("GET /probe.txt? HTTP/1.1")
        return "/probe.txt?" + "q" * (size - fixed)

    def test_request_line_at_the_limit(self):
        response = self.get(self.request_line_of(self.REQUEST_LINE))
        self.assert_status(response, 200)
        self.assertEqual(response.body, b"alive\n")

    def test_request_line_over_the_limit(self):
        response = self.get(self.request_line_of(self.REQUEST_LINE + 1), check=False)
        self.assert_status(response, 414)
        self.assertEqual(response.body, default_page("414 URI Too Long"))
        self.assertEqual(response.header("Connection"), "close")

    def test_request_line_that_never_ends(self):
        # No line end at all: the server must not wait for one for ever, nor keep the bytes.
        connection = self.connect(timeout=10)
        connection.send(b"GET /" + b"a" * 100000)
        response = connection.read_response()
        self.assert_status(response, 414)
        self.assertTrue(connection.wait_closed(10))

    def test_headers_at_the_limit(self):
        # The header block is every byte after the request line, up to the empty line.
        def block(size):
            fixed = len("Host: localhost\r\nX-Fill: \r\n\r\n")
            return [("X-Fill", "v" * (size - fixed))]
        self.assert_status(self.get("/probe.txt", headers=block(self.HEADER_BYTES)), 200)
        too_big = self.get("/probe.txt", headers=block(self.HEADER_BYTES + 1), check=False)
        self.assert_status(too_big, 431)
        self.assertEqual(too_big.body, default_page("431 Request Header Fields Too Large"))

    def test_headers_that_never_end(self):
        connection = self.connect(timeout=10)
        connection.send(b"GET / HTTP/1.1\r\nHost: localhost\r\n")
        try:
            for _ in range(200):
                connection.send(b"X-More: " + b"m" * 500 + b"\r\n")
        except OSError:
            pass                                                    # it already answered and closed
        self.assert_status(connection.read_response(), 431)

    def test_number_of_headers(self):
        def many(count):
            return [("X-%d" % index, "v") for index in range(count - 1)]     # plus Host
        self.assert_status(self.get("/probe.txt", headers=many(self.HEADER_COUNT)), 200)
        self.assert_status(self.get("/probe.txt", headers=many(self.HEADER_COUNT + 1), check=False), 431)

    def test_one_huge_header_name(self):
        response = self.get("/", headers=[("X" * 40000, "v")], check=False)
        self.assert_status(response, 431)


class ErrorPages(WebservTestCase):
    """error_page of the configuration, and the pages the server makes itself."""

    @classmethod
    def build_site(cls, site):
        site.write("www/main/errors/405.html", "custom 405\n")
        site.write("www/main/errors/big.html", "B" * 300000)
        site.extra_locations = """\
    location /custom {
        allow_methods GET;
        error_page 405 /errors/405.html;
        error_page 404 /errors/big.html;
    }
    location /missing-page {
        error_page 404 /errors/does-not-exist.html;
    }
    location /page-is-a-directory {
        error_page 404 /errors;
    }
"""

    def test_custom_page_keeps_the_status(self):
        response = self.get("/nope")
        self.assert_status(response, 404)
        self.assertEqual(response.reason, "Not Found")
        self.assertEqual(response.body, self.site.read("www/main/errors/404.html"))

    def test_custom_page_of_a_location(self):
        response = self.request("DELETE", "/custom/x")
        self.assert_status(response, 405)
        self.assertEqual(response.body, b"custom 405\n")
        self.assertEqual(response.header("Allow"), "GET")
        big = self.get("/custom/nope")
        self.assert_status(big, 404)
        self.assertEqual(len(big.body), 300000)

    def test_error_page_that_does_not_exist(self):
        for target in ("/missing-page/nope", "/page-is-a-directory/nope"):
            response = self.get(target)
            self.assert_status(response, 404)
            self.assertEqual(response.body, default_page("404 Not Found"), target)

    def test_the_error_page_itself_can_be_asked_for(self):
        response = self.get("/errors/404.html")
        self.assert_status(response, 200)                           # as a file it is just a file

    def test_head_of_an_error_has_no_body(self):
        response = self.request("HEAD", "/nope")
        self.assert_status(response, 404)
        self.assertEqual(response.body, b"")
        self.assertEqual(response.header("Content-Length"),
                         str(len(self.site.read("www/main/errors/404.html"))))

    def test_error_before_a_location_is_known_uses_the_default_page(self):
        answer = self.raw(b"GARBAGE\r\n\r\n")
        self.assertTrue(answer.startswith(b"HTTP/1.1 400 Bad Request\r\n"), answer[:60])
        self.assertTrue(answer.endswith(default_page("400 Bad Request")))


if __name__ == "__main__":
    unittest.main()
