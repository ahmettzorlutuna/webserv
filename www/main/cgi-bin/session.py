# A session: the cookie holds only an id. What the server knows about the visitor (a name and
# a number of visits) stays in a file on the server, outside the directories that are served.
import html
import json
import os
import re
import secrets
import sys
import tempfile
import time
from urllib.parse import parse_qs

STORE = os.path.join("..", "..", "sessions")    # www/sessions: the script runs in www/main/cgi-bin
LIFETIME = 30 * 60                              # seconds without a request before a session ends
VALID_ID = re.compile(r"[0-9a-f]{32}")          # the shape of the ids given here; no other is opened
ADDRESS = "/cgi-bin/session.py"

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>session.py</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<main>
<h1>A session</h1>
<p class="lead">The browser holds only an id, in the cookie <code>SESSIONID</code>. The name and the number
of visits are kept on the server, in the file <code>www/sessions/%s...</code></p>
<p id="who">%s</p>
<p id="visits">Visit %d of this session.</p>
<form method="post" action="/cgi-bin/session.py">
<label>Your name <input type="text" name="name" value="%s"></label>
<button type="submit">Remember it</button>
</form>
<form method="post" action="/cgi-bin/session.py">
<button type="submit" name="end" value="1">End the session</button>
</form>
<p class="note">Reload the page: the number grows. A private window, or another browser, gets a session
of its own.</p>
<p><a href="/cgi.html">Back to the CGI page</a></p>
</main>
</body>
</html>
"""


def cookies():
    """The cookies of the request: the server gives the Cookie header as HTTP_COOKIE."""
    found = {}
    for pair in os.environ.get("HTTP_COOKIE", "").split(";"):
        name, _, value = pair.strip().partition("=")
        if name:
            found[name] = value
    return found


def load(session_id):
    """What is kept for this id. None for an id of another shape, without a file, or too old."""
    if not VALID_ID.fullmatch(session_id):
        return None
    path = os.path.join(STORE, session_id)
    try:
        if time.time() - os.path.getmtime(path) > LIFETIME:
            return None
        with open(path, encoding="utf-8") as stream:
            session = json.load(stream)
    except (OSError, ValueError):
        return None
    if not isinstance(session, dict):
        return None
    if not isinstance(session.get("visits"), int) or not isinstance(session.get("name"), str):
        return None
    return session


def save(session_id, session):
    """Writes the whole file under another name first: a reader never finds half a file."""
    os.makedirs(STORE, mode=0o700, exist_ok=True)
    handle, temporary = tempfile.mkstemp(dir=STORE)
    with os.fdopen(handle, "w", encoding="utf-8") as stream:
        json.dump(session, stream)
    os.replace(temporary, os.path.join(STORE, session_id))


def forget(name):
    try:
        os.remove(os.path.join(STORE, name))
    except OSError:
        pass                                    # not there, or another request removed it first


def forget_old():
    """Removes the files nobody asked for during LIFETIME. Done when a session starts."""
    try:
        names = os.listdir(STORE)
    except OSError:
        return                                  # no session was ever kept
    for name in names:
        try:
            if time.time() - os.path.getmtime(os.path.join(STORE, name)) > LIFETIME:
                forget(name)
        except OSError:
            pass


def answer(headers, body=""):
    head = "\r\n".join(headers) + "\r\n\r\n"
    sys.stdout.buffer.write(head.encode("ascii") + body.encode("utf-8", errors="replace"))


def main():
    session_id = cookies().get("SESSIONID", "")
    session = load(session_id)
    new_cookie = []
    if session is None:
        forget_old()
        session_id = secrets.token_hex(16)      # 128 random bits; never the id the client sent
        session = {"visits": 0, "name": ""}
        new_cookie = ["Set-Cookie: SESSIONID=%s; Path=/; HttpOnly; SameSite=Lax" % session_id]

    if os.environ.get("REQUEST_METHOD") == "POST":
        form = parse_qs(sys.stdin.buffer.read().decode("utf-8", errors="replace"))
        redirect = ["Status: 303 See Other", "Location: " + ADDRESS]     # a reload does not send the form again
        if "end" in form:
            forget(session_id)
            answer(redirect + ["Set-Cookie: SESSIONID=; Path=/; Max-Age=0"])
        else:
            session["name"] = form.get("name", [""])[0].strip()[:40]
            save(session_id, session)
            answer(redirect + new_cookie)
        return

    session["visits"] += 1
    save(session_id, session)
    who = "Hello, %s!" % html.escape(session["name"]) if session["name"] else "No name yet."
    page = PAGE % (session_id[:8], who, session["visits"], html.escape(session["name"]))
    answer(["Content-Type: text/html; charset=utf-8"] + new_cookie, page)


main()
