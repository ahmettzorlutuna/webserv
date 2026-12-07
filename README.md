*This project has been created as part of the 42 curriculum by aakpinar, azorlutu.*

# webserv

## Description

webserv is an HTTP/1.1 server written from scratch in C++98. The goal of the project is to learn what really happens between a browser and a web server: sockets, non-blocking I/O, the HTTP protocol and CGI. Where the subject leaves a choice, the configuration file and the behaviour follow nginx.

### What it does

- Serves static websites: index files, directory listing, redirections.
- Answers `GET`, `HEAD`, `POST` and `DELETE`; files can be uploaded and deleted.
- Runs CGI scripts chosen by their file extension, with a time limit of 10 seconds.
- Hosts several sites from one configuration file: different ports, different addresses, and virtual hosts by `server_name`.
- Shows custom error pages, or built-in ones when none are configured.
- Handles keep-alive connections, chunked request bodies and a body size limit per route.
- Bonus: cookies travel to and from the CGI scripts, with a cookie example and a session example; several CGI types run side by side (`python3` and `perl` in the demo).

### How it works

- One thread and a single `poll()` watch everything: the listening sockets, the clients and the pipes of the CGI scripts.
- No socket or pipe is read or written before `poll()` reports it ready, so a slow client or a slow script never blocks the others.
- A CGI script is a child process (`fork` + `execve`) started in the directory of the script; its two pipes are part of the same loop.
- A client that stays silent for 60 seconds is disconnected.

## Instructions

**Requirements:** Linux, `make`, a C++ compiler, `/usr/bin/python3` for the CGI demo and the tests, and `/usr/bin/perl` for the second CGI type.

```sh
make                                # builds ./webserv with -Wall -Wextra -Werror -std=c++98
./webserv                           # the same as ./webserv config/default.conf
./webserv config/small_body.conf    # any other configuration file
```

Start the server from the repository root, because the paths in the shipped configuration files are relative. `Ctrl+C` stops it.

### Try it

Open http://localhost:8080/ in a browser: the main site links to every feature (upload form, CGI forms, directory listing, error pages). http://localhost:8081/ is a second site on another port.

```sh
curl -i http://localhost:8080/                                # 200: a static page
curl -i http://localhost:8080/missing                         # 404: the custom error page
curl -i -F "file=@Makefile" http://localhost:8080/uploads     # 201: the file is stored
curl -i -X DELETE http://localhost:8080/uploads/Makefile      # 204: and deleted again
curl -i "http://localhost:8080/cgi-bin/hello.py?name=42"      # 200: the output of a script
curl -i http://localhost:8080/cgi-bin/infinite.py             # 504: a script stopped after 10 seconds
curl -i --resolve example.com:8080:127.0.0.1 http://example.com:8080/    # the virtual host
curl -i "http://localhost:8080/cgi-bin/hello.pl?name=42"      # bonus: the same greeting by Perl
curl -c /tmp/jar -b /tmp/jar http://localhost:8080/cgi-bin/session.py    # bonus: a session; run it twice, the visits are counted
```

### Configuration file

The syntax is the one of nginx: `server` blocks with `location` blocks inside. The port and the `Host` header choose the server, then the longest matching prefix chooses the location.

| Directive | Context | Example | Meaning |
|---|---|---|---|
| `listen` | server | `listen 127.0.0.1:8081;` | Address and port. `listen 8080;` means every interface. |
| `server_name` | server | `server_name example.com;` | Names of a virtual host. The first server of a port is its default. |
| `root` | server, location | `root ./www/main;` | Directory the request path is added to. |
| `alias` | location | `alias ./www/subject_root;` | Directory that replaces the prefix of the location. |
| `index` | server, location | `index index.html;` | File served when a directory is requested. |
| `autoindex` | server, location | `autoindex on;` | Lists a directory that has no index file. |
| `allow_methods` | server, location | `allow_methods GET HEAD POST;` | Accepted methods, the others get 405. Default: `GET HEAD`. |
| `return` | server, location | `return 301 /;` | Redirection (301, 302, 303, 307 or 308). |
| `error_page` | server, location | `error_page 404 /errors/404.html;` | Page shown for the listed status codes. |
| `client_max_body_size` | server, location | `client_max_body_size 10m;` | Largest request body, a bigger one gets 413. Default: `1m`; `0` means no limit. |
| `upload_store` | location | `upload_store ./www/main/uploads;` | Directory where `POST` stores the uploaded files. |
| `cgi` | location | `cgi .py /usr/bin/python3;` | Files with this extension are run by this program. One line per extension. |

`config/default.conf` uses every directive and is commented.

### Tests

```sh
tests/run_all.sh    # about three minutes, ends with "== every check passed"
```

It runs the unit tests (C++), the end-to-end tests against the real `./webserv` (Python 3.8+, standard library only) and checks of the subject's rules, for example that a socket is only read or written after `poll()` reported it. `tests/run_42_tester.sh` runs the tester from the subject page.

## Resources

- [RFC 9110](https://www.rfc-editor.org/rfc/rfc9110) and [RFC 9112](https://www.rfc-editor.org/rfc/rfc9112): HTTP semantics and the HTTP/1.1 message format (methods, status codes, headers, chunked bodies). [RFC 1945](https://www.rfc-editor.org/rfc/rfc1945) for HTTP/1.0.
- [RFC 3875](https://www.rfc-editor.org/rfc/rfc3875): CGI/1.1, the environment variables and the output of a script.
- [RFC 7578](https://www.rfc-editor.org/rfc/rfc7578): `multipart/form-data`, the format of an upload form.
- [nginx documentation](https://nginx.org/en/docs/), above all [How nginx processes a request](https://nginx.org/en/docs/http/request_processing.html) and the [core module](https://nginx.org/en/docs/http/ngx_http_core_module.html): our reference for the configuration file. Many answers were compared with a real nginx.
- [Beej's Guide to Network Programming](https://beej.us/guide/bgnet/): sockets, `poll()` and non-blocking I/O.
- Manual pages: [`poll(2)`](https://man7.org/linux/man-pages/man2/poll.2.html), [`socket(7)`](https://man7.org/linux/man-pages/man7/socket.7.html), [`pipe(7)`](https://man7.org/linux/man-pages/man7/pipe.7.html).
- [MDN: HTTP](https://developer.mozilla.org/en-US/docs/Web/HTTP): a readable overview of headers and status codes.

### AI usage

AI tools were used as an assistant in these parts of the work:

- **Planning:** turning the subject into a roadmap of phases, with a checklist of its rules.
- **Splitting the work:** dividing the project into two halves that could be built in parallel, and defining the interfaces between them:
  - **aakpinar** built the core: configuration, sockets, the `poll()` loop, connections and timeouts, routing, CGI processes;
  - **azorlutu** built the HTTP layer: request parsing, responses and error pages, static files, uploads and deletion, the environment and the output of a CGI.
- **Testing:** listing the cases worth testing (malformed requests, limits, timeouts, lost connections) and helping to write the test scripts in `tests/`.
