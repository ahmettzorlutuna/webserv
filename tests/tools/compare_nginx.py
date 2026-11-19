#!/usr/bin/env python3
"""Sends the same raw requests to webserv and to a real nginx, and compares the answers.

    python3 tests/tools/compare_nginx.py

nginx is the reference the subject names. A private nginx is started as the current user on
a free port, with a configuration that describes the same test site as ours. Every request
is sent to both servers, byte for byte; the status codes are printed side by side.

Where the two differ, the difference has to be one of the known ones listed below, each
with its reason. A difference that is not in the list fails the script: either it is a bug,
or it is a decision that has to be written down here.

Exit status 0: no unexpected difference; 1: at least one; 2: nginx is not installed.
"""
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "e2e"))
import harness                                                          # noqa: E402
from harness import build_request                                       # noqa: E402

NGINX_CONFIG = """\
worker_processes 1;
daemon off;
pid {prefix}/nginx.pid;
error_log {prefix}/error.log;
events {{ worker_connections 256; }}
http {{
    access_log off;
    client_body_temp_path {prefix}/body;
    proxy_temp_path {prefix}/proxy;
    fastcgi_temp_path {prefix}/fastcgi;
    uwsgi_temp_path {prefix}/uwsgi;
    scgi_temp_path {prefix}/scgi;
    client_max_body_size 1m;

    server {{
        listen 127.0.0.1:{port};
        server_name localhost;
        root {root}/www/main;
        index index.html;
        error_page 404 /errors/404.html;
        location /listing {{ autoindex on; }}
        location /old-page {{ return 301 /; }}
        location /kapouet {{ alias {root}/www/kapouet; }}
    }}
    server {{
        listen 127.0.0.1:{port};
        server_name example.com;
        root {root}/www/second;
    }}
}}
"""

# name, the raw request. "Host: localhost" and a Content-Length are added by build_request().
REQUESTS = (
    ("GET /", build_request("GET", "/")),
    ("GET of a file", build_request("GET", "/probe.txt")),
    ("HEAD /", build_request("HEAD", "/")),
    ("GET of a missing file", build_request("GET", "/nope")),
    ("HEAD of a missing file", build_request("HEAD", "/nope")),
    ("directory without the slash", build_request("GET", "/docs")),
    ("directory with an index", build_request("GET", "/docs/")),
    ("directory without an index", build_request("GET", "/no-index/")),
    ("directory listing", build_request("GET", "/listing/")),
    ("return 301", build_request("GET", "/old-page")),
    ("alias of the subject", build_request("GET", "/kapouet/pouic/toto/pouet")),
    ("query string", build_request("GET", "/probe.txt?a=1&b=2")),
    ("escaped name", build_request("GET", "/listing/two%20words.txt")),
    ("dots inside the site", build_request("GET", "/docs/../probe.txt")),
    ("dots above the root", build_request("GET", "/../etc/passwd")),
    ("escaped dots above the root", build_request("GET", "/%2e%2e/%2e%2e/etc/passwd")),
    ("escaped NUL", build_request("GET", "/probe.txt%00")),
    ("broken escape", build_request("GET", "/%zz")),
    ("two slashes before a directory", build_request("GET", "//docs")),
    ("POST with a body to a file", build_request("POST", "/probe.txt", body=b"x")),
    ("POST without a length", b"POST / HTTP/1.1\r\nHost: localhost\r\n\r\n"),
    ("DELETE of a file", build_request("DELETE", "/probe.txt")),
    ("PUT", build_request("PUT", "/x", body=b"x")),
    ("unknown method", build_request("FOO", "/")),
    ("lowercase method", build_request("get", "/")),
    ("HTTP/1.0 without Host", b"GET /probe.txt HTTP/1.0\r\n\r\n"),
    ("HTTP/1.1 without Host", b"GET /probe.txt HTTP/1.1\r\n\r\n"),
    ("HTTP/2.0 in the request line", build_request("GET", "/", version="HTTP/2.0")),
    ("HTTP/1.2 in the request line", build_request("GET", "/", version="HTTP/1.2")),
    ("no version", b"GET /\r\nHost: localhost\r\n\r\n"),
    ("name of the second server", build_request("GET", "/", [("Host", "example.com")])),
    ("unknown name", build_request("GET", "/", [("Host", "unknown.test")])),
    ("two Host headers", b"GET / HTTP/1.1\r\nHost: localhost\r\nHost: example.com\r\n\r\n"),
    ("absolute target", b"GET http://localhost/probe.txt HTTP/1.1\r\nHost: localhost\r\n\r\n"),
    ("request line of 9000 bytes", build_request("GET", "/" + "a" * 9000)),
    ("headers of 40000 bytes", build_request("GET", "/", [("X-Fill", "v" * 40000)])),
    ("a length and a coding", b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1\r\n"
                              b"Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n"),
    ("length that is no number", b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: abc\r\n\r\n"),
    ("unknown transfer coding", b"POST / HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: gzip\r\n\r\n"),
    ("body over the limit", b"POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 2000000\r\n\r\n"),
    ("header line without a colon", b"GET / HTTP/1.1\r\nHost: localhost\r\nbroken line\r\n\r\n"),
    ("garbage", b"this is no request\r\n\r\n"),
)

# name of the request -> (our status, nginx's status, why we differ on purpose).
KNOWN = {
    "directory without an index": (404, 403, "the 42 tester asks for 404; nginx forbids the listing"),
    "PUT": (501, 405, "a method the server does not implement is 501 (RFC 9110); nginx knows PUT"),
    "unknown method": (501, 405, "same: nginx answers 405 to every method it has no handler for"),
    "HTTP/1.2 in the request line": (505, 200, "only 1.0 and 1.1 are spoken; nginx treats 1.x as 1.1"),
    "no version": (400, None, "that is HTTP/0.9: nginx answers in 0.9, without a status line; we refuse it"),
    "absolute target": (400, 200, "only origin-form targets; the absolute form is for proxies"),
    "headers of 40000 bytes": (431, 400, "431 is the exact status; nginx keeps its older 400"),
}


def first_answer(port, data):
    """(status, Location header) of the first answer, or (None, None) when there is none."""
    try:
        with harness.Connection(port, timeout=3) as connection:
            connection.send(data)
            connection.half_close()
            answer = connection.read_all()
    except (harness.HttpError, OSError):
        return None, None
    if not answer.startswith(b"HTTP/1.1 "):
        return None, None
    location = None
    for line in answer.split(b"\r\n\r\n", 1)[0].split(b"\r\n")[1:]:
        if line.lower().startswith(b"location:"):
            location = line.split(b":", 1)[1].strip().decode("latin-1")
    return int(answer[9:12]), location


def main():
    nginx = shutil.which("nginx") or ("/usr/sbin/nginx" if os.path.exists("/usr/sbin/nginx") else None)
    if nginx is None:
        print("nginx is not installed: nothing to compare with")
        return 2

    site = harness.Site()
    server = site.start_server()
    prefix = site.path("nginx")
    os.makedirs(prefix)
    nginx_port = harness.free_port()
    config = site.write("nginx/nginx.conf", NGINX_CONFIG.format(prefix=prefix, port=nginx_port, root=site.root))
    log = open(os.path.join(prefix, "output.log"), "wb")
    reference = subprocess.Popen([nginx, "-p", prefix, "-c", config, "-e", os.path.join(prefix, "error.log")],
                                 stdout=log, stderr=log)
    unexpected = 0
    try:
        ready = harness.wait_until(lambda: first_answer(nginx_port, build_request("GET", "/"))[0] == 200, 5)
        if not ready:
            log.flush()
            print("nginx did not start:\n" + open(os.path.join(prefix, "output.log")).read())
            return 2
        version = subprocess.run([nginx, "-v"], stderr=subprocess.PIPE).stderr.decode().strip()
        print("compared with %s\n" % version)
        print("%-34s %8s %8s" % ("request", "webserv", "nginx"))
        for name, request in REQUESTS:
            ours, our_location = first_answer(site.port, request)
            theirs, their_location = first_answer(nginx_port, request)
            note = ""
            if ours != theirs:
                known = KNOWN.get(name)
                if known is not None and (ours, theirs) == known[:2]:
                    note = "known: " + known[2]
                else:
                    note = "UNEXPECTED DIFFERENCE"
                    unexpected += 1
            elif our_location is not None and their_location is not None:
                # nginx writes the whole address, we write the path: both are valid (RFC 9110).
                path = "/" + their_location.split("://", 1)[-1].split("/", 1)[-1] if "://" in their_location \
                    else their_location
                if path != our_location:
                    note = "UNEXPECTED: Location %s, nginx %s" % (our_location, their_location)
                    unexpected += 1
            print("%-34s %8s %8s  %s" % (name, ours, theirs, note))
    finally:
        reference.terminate()
        reference.wait()
        log.close()
        server.stop()
        site.remove()
    print()
    if unexpected:
        print("== %d unexpected difference(s) from nginx" % unexpected)
        return 1
    print("== the same as nginx, except for the differences that are known and wanted")
    return 0


if __name__ == "__main__":
    sys.exit(main())
