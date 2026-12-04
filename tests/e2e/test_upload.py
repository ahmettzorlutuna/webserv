"""Uploads and DELETE against the real server: a raw body, a multipart form, the size
limit, the names of the stored files, and what cannot be deleted.

    python3 -m unittest discover -s tests/e2e -p test_upload.py -v
"""
import os
import re
import unittest

import harness
from harness import WebservTestCase, build_request, chunked, multipart

NOT_ROOT = unittest.skipIf(os.geteuid() == 0, "root can write everywhere")
LIMIT = 1024 * 1024                 # client_max_body_size of the test site: 1m
STORE = "www/main/uploads"


class UploadCase(WebservTestCase):
    """Helpers shared by the upload tests; every test starts with an empty store."""

    def setUp(self):
        self.empty_store()

    def empty_store(self):
        for name in self.stored():
            os.remove(self.site.path(STORE, name))

    def stored(self):
        """The names in the upload store, sorted."""
        return sorted(name for name in os.listdir(self.site.path(STORE)) if name != ".keep")

    def content(self, name):
        return self.site.read(STORE + "/" + name)

    def post(self, target, body, headers=None, **options):
        return self.request("POST", target, headers, body, **options)

    def post_form(self, parts, target="/uploads", boundary=None, **options):
        if boundary is None:
            body, content_type = multipart(parts)
        else:
            body, content_type = multipart(parts, boundary)
        return self.post(target, body, [("Content-Type", content_type)], **options)


class RawUploads(UploadCase):
    """POST with any other Content-Type: the whole body is one file."""

    def test_upload_download_delete(self):
        created = self.post("/uploads/notes.txt", b"first line\nsecond line\n")
        self.assert_status(created, 201)
        self.assertEqual(created.header("Location"), "/uploads/notes.txt")
        self.assertEqual(created.header("Content-Type"), "text/html; charset=utf-8")
        self.assertIn(b'<a href="/uploads/notes.txt">notes.txt</a>', created.body)
        self.assertEqual(self.content("notes.txt"), b"first line\nsecond line\n")

        got = self.get("/uploads/notes.txt")
        self.assert_status(got, 200)
        self.assertEqual(got.body, b"first line\nsecond line\n")
        self.assertEqual(got.header("Content-Type"), "text/plain")

        deleted = self.request("DELETE", "/uploads/notes.txt")
        self.assert_status(deleted, 204)
        self.assertEqual(deleted.body, b"")
        self.assertEqual(deleted.reason, "No Content")
        self.assertEqual(self.stored(), [])
        self.assert_status(self.get("/uploads/notes.txt"), 404)
        self.assert_status(self.request("DELETE", "/uploads/notes.txt"), 404)

    def test_every_byte_value_arrives_unchanged(self):
        body = bytes(bytearray(range(256))) * 2048                  # 512 KiB
        self.assert_status(self.post("/uploads/all.bin", body, timeout=20), 201)
        self.assertTrue(self.content("all.bin") == body, "the stored file differs from the body")
        self.assertTrue(self.get("/uploads/all.bin", timeout=20).body == body)

    def test_chunked_body(self):
        body = (b"0123456789abcdef" * 4096)[:60001]
        for sizes in ([1], [7], [1, 2, 3, 5, 8, 13], [4096], [60001], [65536]):
            self.empty_store()
            response = self.post("/uploads/chunked.bin", chunked(body[:20000] if sizes == [1] else body, sizes),
                                 [("Transfer-Encoding", "chunked")], timeout=20)
            self.assert_status(response, 201)
            expected = body[:20000] if sizes == [1] else body
            self.assertTrue(self.content("chunked.bin") == expected, "chunks of %r" % sizes)

    def test_chunk_extensions_and_trailers_are_dropped(self):
        encoded = chunked(b"hello world", [5], extension=b";name=value", trailers=b"X-Checksum: 1\r\n")
        self.assert_status(self.post("/uploads/ext.txt", encoded, [("Transfer-Encoding", "chunked")]), 201)
        self.assertEqual(self.content("ext.txt"), b"hello world")

    def test_chunk_sizes_in_any_letter_case_and_with_zeros(self):
        encoded = b"A\r\n0123456789\r\n00a\r\nabcdefghij\r\n000\r\n\r\n"
        self.assert_status(self.post("/uploads/hex.txt", encoded, [("Transfer-Encoding", "chunked")]), 201)
        self.assertEqual(self.content("hex.txt"), b"0123456789abcdefghij")

    def test_empty_body_is_an_empty_file(self):
        # The 42 tester posts 0 bytes and wants a 2xx.
        for headers, body in (([], b""), ([("Transfer-Encoding", "chunked")], b"0\r\n\r\n")):
            self.empty_store()
            response = self.post("/uploads/empty.txt", body, headers)
            self.assert_status(response, 201)
            self.assertEqual(self.content("empty.txt"), b"")
        self.assertEqual(self.get("/uploads/empty.txt").body, b"")

    def test_an_existing_file_is_never_overwritten(self):
        locations = []
        for index in range(4):
            response = self.post("/uploads/photo.png", ("version %d" % index).encode())
            self.assert_status(response, 201)
            locations.append(response.header("Location"))
        self.assertEqual(locations, ["/uploads/photo.png", "/uploads/photo_1.png", "/uploads/photo_2.png",
                                     "/uploads/photo_3.png"])
        self.assertEqual(self.content("photo.png"), b"version 0")
        self.assertEqual(self.content("photo_3.png"), b"version 3")
        # A name without an extension, and one that is taken by a directory.
        self.post("/uploads/README", b"a")
        self.assertEqual(self.post("/uploads/README", b"b").header("Location"), "/uploads/README_1")
        os.mkdir(self.site.path(STORE, "folder"))
        try:
            self.assertEqual(self.post("/uploads/folder", b"c").header("Location"), "/uploads/folder_1")
        finally:
            os.rmdir(self.site.path(STORE, "folder"))

    def test_name_comes_from_the_last_part_of_the_path(self):
        self.assertEqual(self.post("/uploads/a/b/deep.txt", b"x").header("Location"), "/uploads/deep.txt")
        self.assertEqual(self.post("/uploads/my%20file%231.txt", b"y").header("Location"),
                         "/uploads/my%20file%231.txt")
        self.assertEqual(self.post("/uploads/x%2fslash.txt", b"z").header("Location"), "/uploads/slash.txt")
        self.assertEqual(self.stored(), ["deep.txt", "my file#1.txt", "slash.txt"])
        self.assertEqual(self.get("/uploads/my%20file%231.txt").body, b"y")

    def test_path_without_a_name_gets_a_generated_one(self):
        for target in ("/uploads", "/uploads/", "/uploads/a/b/"):
            self.empty_store()
            response = self.post(target, b"data")
            self.assert_status(response, 201)
            names = self.stored()
            self.assertEqual(len(names), 1)
            self.assertTrue(re.match(r"^upload_\d+$", names[0]), names[0])
            self.assertEqual(response.header("Location"), "/uploads/" + names[0])

    def test_names_that_cannot_be_file_names(self):
        self.assert_status(self.post("/uploads/" + "n" * 201, b"long"), 201)       # too long for a name
        self.assert_status(self.post("/uploads/back%5Cslash", b"backslash"), 201)
        for name in self.stored():
            self.assertTrue(re.match(r"^upload_\d+(_\d+)?$", name), name)
        self.assertEqual(len(self.stored()), 2)

    def test_dots_in_the_path_never_leave_the_store(self):
        # ".." is resolved before the location is chosen: these are POSTs to "/", which has none.
        for target in ("/uploads/..", "/uploads/../x.txt", "/uploads/%2e%2e/x.txt", "/uploads/a/../../x.txt"):
            self.assert_status(self.post(target, b"x"), 405)
        self.assert_status(self.post("/uploads/../../x.txt", b"x", check=False), 400)
        self.assertEqual(self.stored(), [])
        self.assertFalse(os.path.exists(self.site.path("www/main/x.txt")))
        self.assertFalse(os.path.exists(self.site.path("www/x.txt")))

    def test_hidden_name_is_stored_as_asked(self):
        self.assertEqual(self.post("/uploads/.profile", b"x").header("Location"), "/uploads/.profile")

    def test_content_type_does_not_matter(self):
        for index, content_type in enumerate(("application/octet-stream", "text/plain; charset=utf-8",
                                              "application/x-www-form-urlencoded", "x/y", "")):
            headers = [("Content-Type", content_type)] if content_type else []
            self.assert_status(self.post("/uploads/type%d" % index, b"a=1&b=2", headers), 201)
        self.assertEqual(len(self.stored()), 5)

    def test_two_uploads_on_one_connection(self):
        connection = self.connect()
        first = connection.request("POST", "/uploads/one.txt", body=b"1")
        second = connection.request("POST", "/uploads/two.txt", body=b"22")
        self.assertEqual((first.status, second.status), (201, 201))
        self.assertEqual(first.header("Connection"), "keep-alive")
        self.assertEqual((self.content("one.txt"), self.content("two.txt")), (b"1", b"22"))

    def test_get_and_head_of_the_store(self):
        self.post("/uploads/seen.txt", b"x")
        listing = self.get("/uploads/")
        self.assert_status(listing, 200)                            # autoindex is on
        self.assertIn(b'<a href="seen.txt">seen.txt</a>', listing.body)
        self.assert_status(self.request("HEAD", "/uploads/seen.txt"), 200)


class BodyLimit(UploadCase):
    """client_max_body_size: the answer is 413 as soon as the body is known to be too big."""

    def test_body_of_exactly_the_limit(self):
        response = self.post("/uploads/limit.bin", b"L" * LIMIT, timeout=20)
        self.assert_status(response, 201)
        self.assertEqual(len(self.content("limit.bin")), LIMIT)

    def test_one_byte_more(self):
        response = self.post("/uploads/over.bin", b"L" * (LIMIT + 1), timeout=20, check=False)
        self.assert_status(response, 413)
        self.assertEqual(response.header("Connection"), "close")
        self.assertEqual(self.stored(), [])

    def test_announced_size_is_refused_before_the_body_is_sent(self):
        connection = self.connect()
        connection.send(b"POST /uploads/huge.bin HTTP/1.1\r\nHost: localhost\r\n"
                        b"Content-Length: 99999999999\r\n\r\n")
        response = connection.read_response()
        self.assert_status(response, 413)
        self.assertEqual(response.reason, "Content Too Large")
        self.assertTrue(connection.wait_closed(10))
        self.assertEqual(self.stored(), [])

    def test_chunked_body_at_and_over_the_limit(self):
        at_limit = self.post("/uploads/chunked.bin", chunked(b"c" * LIMIT, [65536]),
                             [("Transfer-Encoding", "chunked")], timeout=20)
        self.assert_status(at_limit, 201)
        self.empty_store()
        over = self.post("/uploads/chunked.bin", chunked(b"c" * (LIMIT + 1), [65536]),
                         [("Transfer-Encoding", "chunked")], timeout=20, check=False)
        self.assert_status(over, 413)
        self.assertEqual(self.stored(), [])

    def test_one_chunk_bigger_than_the_limit(self):
        connection = self.connect()
        connection.send(b"POST /uploads/x HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n"
                        b"7fffffff\r\n")
        self.assert_status(connection.read_response(), 413)
        self.assertEqual(self.stored(), [])

    def test_size_is_checked_before_the_method(self):
        # A body over the limit is a 413 even where POST is not allowed at all (nginx too).
        response = self.post("/probe.txt", b"x" * (LIMIT + 1), timeout=20, check=False)
        self.assert_status(response, 413)
        self.assert_status(self.post("/probe.txt", b"x" * LIMIT, timeout=20), 405)

    def test_expect_continue(self):
        connection = self.connect()
        connection.send(b"POST /uploads/expect.txt HTTP/1.1\r\nHost: localhost\r\nContent-Length: 5\r\n"
                        b"Expect: 100-continue\r\n\r\n")
        interim = connection.read_response()
        self.assertEqual((interim.status, interim.reason), (100, "Continue"))
        connection.send(b"hello")
        self.assert_status(connection.read_response(), 201)
        self.assertEqual(self.content("expect.txt"), b"hello")

    def test_expect_continue_for_a_body_that_is_too_big(self):
        connection = self.connect()
        connection.send(b"POST /uploads/expect.txt HTTP/1.1\r\nHost: localhost\r\nContent-Length: 2000000\r\n"
                        b"Expect: 100-continue\r\n\r\n")
        self.assert_status(connection.read_response(), 413)         # no "100 Continue" first
        self.assertEqual(self.stored(), [])


class MultipartUploads(UploadCase):
    """multipart/form-data, what a browser form and `curl -F` send."""

    def test_one_file(self):
        response = self.post_form([("file", "report.txt", b"the report\n", "text/plain")])
        self.assert_status(response, 201)
        self.assertEqual(response.header("Location"), "/uploads/report.txt")
        self.assertEqual(self.content("report.txt"), b"the report\n")

    def test_several_files_and_fields(self):
        response = self.post_form([
            ("title", None, b"only a field", None),
            ("first", "a.txt", b"AAA", "text/plain"),
            ("second", "b.bin", b"\x00\x01\x02", "application/octet-stream"),
            ("note", None, b"another field", None),
            ("third", "c.txt", b"", "text/plain"),                  # an empty file is a file
        ])
        self.assert_status(response, 201)
        self.assertEqual(self.stored(), ["a.txt", "b.bin", "c.txt"])
        self.assertEqual(response.header("Location"), "/uploads/a.txt")     # the first one
        for name in ("a.txt", "b.bin", "c.txt"):
            self.assertIn(('<a href="/uploads/%s">%s</a>' % (name, name)).encode(), response.body)
        self.assertEqual(self.content("b.bin"), b"\x00\x01\x02")
        self.assertEqual(self.content("c.txt"), b"")

    def test_file_name_outside_ascii(self):
        # A browser sends the name in the encoding of its page, UTF-8. The answer shows the name
        # and says which encoding it is in: a browser that has to guess shows other letters.
        name = u"\u00f6dev \u00e7\u0131kt\u0131s\u0131.txt"         # Turkish for "homework output"
        address = "/uploads/%C3%B6dev%20%C3%A7%C4%B1kt%C4%B1s%C4%B1.txt"
        response = self.post_form([("file", name, b"homework\n", "text/plain")])
        self.assert_status(response, 201)
        self.assertEqual(self.stored(), [name])
        self.assertEqual(response.header("Location"), address)
        self.assertEqual(response.header("Content-Type"), "text/html; charset=utf-8")
        self.assertIn((u'<a href="%s">%s</a>' % (address, name)).encode("utf-8"), response.body)
        self.assertEqual(self.get(address).body, b"homework\n")
        self.assert_status(self.request("DELETE", address), 204)
        self.assertEqual(self.stored(), [])

    def test_binary_content_with_line_ends_and_dashes(self):
        tricky = b"\r\n--not the boundary\r\n\r\n--" + bytes(bytearray(range(256))) * 64 + b"\r\n--\r\n"
        self.assert_status(self.post_form([("file", "tricky.bin", tricky, None)]), 201)
        self.assertTrue(self.content("tricky.bin") == tricky)

    def test_file_names_are_reduced_to_their_last_part(self):
        self.post_form([("f", "../../etc/passwd", b"1", None)])
        self.post_form([("f", "C:\\fakepath\\photo.jpg", b"2", None)])
        self.post_form([("f", "/abs/path/doc.pdf", b"3", None)])
        self.assertEqual(self.stored(), ["doc.pdf", "passwd", "photo.jpg"])
        self.assertFalse(os.path.exists(self.site.path("www/etc/passwd")))

    def test_names_with_nothing_usable_get_a_generated_one(self):
        for filename in ("..", ".", "dir/", "a" * 300):
            self.empty_store()
            self.assert_status(self.post_form([("f", filename, b"data", None)]), 201)
            self.assertTrue(re.match(r"^upload_\d+$", self.stored()[0]), filename)

    def test_same_name_twice_in_one_form(self):
        self.post_form([("a", "same.txt", b"one", None), ("b", "same.txt", b"two", None)])
        self.assertEqual(self.stored(), ["same.txt", "same_1.txt"])
        self.assertEqual((self.content("same.txt"), self.content("same_1.txt")), (b"one", b"two"))

    def test_form_without_a_file(self):
        self.assert_status(self.post_form([("title", None, b"just text", None)]), 400)
        self.assert_status(self.post_form([("file", "", b"", "application/octet-stream")]), 400)    # nothing chosen
        self.assert_status(self.post_form([]), 400)
        self.assertEqual(self.stored(), [])

    def test_quoted_and_odd_boundaries(self):
        body, _ = multipart([("f", "q.txt", b"quoted", None)], "simple-boundary")
        quoted = self.post("/uploads", body, [("Content-Type", 'multipart/form-data; boundary="simple-boundary"')])
        self.assert_status(quoted, 201)
        body, _ = multipart([("f", "p.txt", b"with a parameter", None)], "b1")
        extra = self.post("/uploads", body, [("Content-Type", "Multipart/Form-Data; charset=utf-8; BOUNDARY=b1")])
        self.assert_status(extra, 201)
        self.assertEqual(self.stored(), ["p.txt", "q.txt"])

    def test_broken_forms(self):
        good, content_type = multipart([("f", "a.txt", b"x", None)])
        broken = (
            (good, "multipart/form-data"),                                  # no boundary
            (good, "multipart/form-data; boundary="),
            (good, "multipart/form-data; boundary=another"),
            (good, 'multipart/form-data; boundary="never closed'),
            (good[:-6], content_type),                                      # the last boundary is cut
            (good.replace(b"\r\n\r\n", b"\r\n", 1), content_type),          # no empty line in the part
            (b"no parts at all", content_type),
            (b"", content_type),
        )
        for body, value in broken:
            response = self.post("/uploads", body, [("Content-Type", value)])
            self.assert_status(response, 400)
        self.assertEqual(self.stored(), [])

    def test_form_at_the_size_limit(self):
        head, content_type = multipart([("f", "big.bin", b"", None)])
        room = LIMIT - len(head)
        body, content_type = multipart([("f", "big.bin", b"B" * room, None)])
        self.assertEqual(len(body), LIMIT)
        self.assert_status(self.post("/uploads", body, [("Content-Type", content_type)], timeout=20), 201)
        self.assertEqual(len(self.content("big.bin")), room)

    def test_chunked_form(self):
        body, content_type = multipart([("f", "chunked-form.txt", b"sent in chunks", None)])
        response = self.post("/uploads", chunked(body, [10]),
                             [("Content-Type", content_type), ("Transfer-Encoding", "chunked")])
        self.assert_status(response, 201)
        self.assertEqual(self.content("chunked-form.txt"), b"sent in chunks")


class Delete(UploadCase):
    """DELETE removes one file of a location that allows it, and nothing else."""

    def test_delete_is_answered_without_a_body(self):
        self.site.write(STORE + "/victim.txt", "bye")
        response = self.request("DELETE", "/uploads/victim.txt")
        self.assert_status(response, 204)
        self.assertEqual(response.all("Content-Length"), [])
        self.assertEqual(response.all("Content-Type"), [])
        self.assertEqual(response.header("Connection"), "keep-alive")

    def test_what_follows_a_204_is_the_next_answer(self):
        self.site.write(STORE + "/victim.txt", "bye")
        connection = self.connect()
        connection.send(build_request("DELETE", "/uploads/victim.txt") + build_request("GET", "/probe.txt"))
        self.assert_status(connection.read_response("DELETE"), 204)
        self.assertEqual(connection.read_response().body, b"alive\n")

    def test_file_that_does_not_exist(self):
        self.assert_status(self.request("DELETE", "/uploads/nope.txt"), 404)

    def test_directory_is_not_deleted(self):
        os.makedirs(self.site.path(STORE, "folder"))
        try:
            for target in ("/uploads/folder", "/uploads/folder/", "/uploads", "/uploads/"):
                self.assert_status(self.request("DELETE", target), 403)
            self.assertTrue(os.path.isdir(self.site.path(STORE, "folder")))
        finally:
            os.rmdir(self.site.path(STORE, "folder"))

    def test_delete_where_it_is_not_allowed(self):
        response = self.request("DELETE", "/probe.txt")
        self.assert_status(response, 405)
        self.assertEqual(response.header("Allow"), "GET, HEAD")
        # ".." is resolved first: this is a DELETE of /probe.txt, not of something in the store.
        self.assert_status(self.request("DELETE", "/uploads/../probe.txt"), 405)
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")

    def test_delete_with_a_body(self):
        self.site.write(STORE + "/victim.txt", "bye")
        self.assert_status(self.request("DELETE", "/uploads/victim.txt", body=b"ignored"), 204)
        self.assertEqual(self.stored(), [])

    def test_name_with_escapes(self):
        self.site.write(STORE + "/two words.txt", "x")
        self.assert_status(self.request("DELETE", "/uploads/two%20words.txt"), 204)
        self.assertEqual(self.stored(), [])

    def test_link_is_removed_not_its_target(self):
        os.symlink(self.site.path("www/main/probe.txt"), self.site.path(STORE, "link.txt"))
        self.assert_status(self.request("DELETE", "/uploads/link.txt"), 204)
        self.assertEqual(self.stored(), [])
        self.assertEqual(self.get("/probe.txt").body, b"alive\n")

    def test_link_in_the_store_is_never_written_through(self):
        # A link that leads nowhere looks like a free name to stat(); a file written under it
        # would be created where the link points to, outside the store.
        outside = self.site.path("www/outside-the-store.txt")
        os.symlink(outside, self.site.path(STORE, "linked.txt"))
        try:
            response = self.post("/uploads/linked.txt", b"data")
            self.assert_status(response, 201)
            self.assertEqual(response.header("Location"), "/uploads/linked_1.txt")
            self.assertEqual(self.content("linked_1.txt"), b"data")
            self.assertFalse(os.path.exists(outside), "the upload was written through the link")
            form = self.post_form([("f", "linked.txt", b"form", None)])
            self.assertEqual(form.header("Location"), "/uploads/linked_2.txt")
            self.assertFalse(os.path.exists(outside))
        finally:
            os.remove(self.site.path(STORE, "linked.txt"))

    @NOT_ROOT
    def test_store_that_cannot_be_listed(self):
        os.chmod(self.site.path(STORE), 0o333)                      # write, but not read
        try:
            self.assert_status(self.post("/uploads/blind.txt", b"x"), 403)
        finally:
            os.chmod(self.site.path(STORE), 0o755)
        self.assertEqual(self.stored(), [])

    @NOT_ROOT
    def test_file_in_a_directory_that_cannot_be_written(self):
        self.site.write(STORE + "/kept.txt", "stays")
        os.chmod(self.site.path(STORE), 0o555)
        try:
            self.assert_status(self.request("DELETE", "/uploads/kept.txt"), 403)
            self.assert_status(self.post("/uploads/new.txt", b"x"), 403)
        finally:
            os.chmod(self.site.path(STORE), 0o755)
        self.assertEqual(self.stored(), ["kept.txt"])


class StoresThatCannotBeUsed(WebservTestCase):
    """Locations whose upload_store is missing or wrong."""

    @classmethod
    def build_site(cls, site):
        site.write("www/main/not-a-directory", "a file")
        site.extra_locations = """\
    location /no-store {
        allow_methods GET POST;
    }
    location /store-is-a-file {
        allow_methods POST;
        upload_store ROOT/www/main/not-a-directory;
    }
    location /store-is-missing {
        allow_methods POST;
        upload_store ROOT/www/main/does/not/exist;
    }
""".replace("ROOT", site.root)

    def test_location_without_a_store_does_not_take_uploads(self):
        response = self.request("POST", "/no-store/x.txt", body=b"x", check=False)
        self.assert_status(response, 405)

    def test_store_that_is_no_directory(self):
        for target in ("/store-is-a-file/x.txt", "/store-is-missing/x.txt"):
            response = self.request("POST", target, body=b"x")
            self.assert_status(response, 500)
            self.assertEqual(response.header("Connection"), "keep-alive")
        self.assertEqual(self.site.read("www/main/not-a-directory"), b"a file")


if __name__ == "__main__":
    unittest.main()
