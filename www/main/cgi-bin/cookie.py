# A cookie without a session: the browser keeps the value itself and sends it back with every
# request. Here the value is the language of the greeting. POST sets the cookie or deletes it.
import html
import os
import sys
from urllib.parse import parse_qs

GREETINGS = {"en": "Hello!", "tr": "Merhaba!", "fr": "Bonjour!"}
ADDRESS = "/cgi-bin/cookie.py"

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>cookie.py</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<main>
<h1 id="greeting">%s</h1>
<p class="lead">The language of this greeting is kept by the browser, in the cookie <code>lang</code>.
The server keeps nothing.</p>
<p id="received">%s</p>
<form method="post" action="/cgi-bin/cookie.py">
<button type="submit" name="lang" value="en">English</button>
<button type="submit" name="lang" value="tr">Turkish</button>
<button type="submit" name="lang" value="fr">French</button>
<button type="submit" name="forget" value="1">Delete the cookie</button>
</form>
<p class="note">A button answers with <code>Set-Cookie</code>; from then on the browser sends
<code>Cookie: lang=...</code> with every request, for one hour.</p>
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


def answer(headers, body=""):
    head = "\r\n".join(headers) + "\r\n\r\n"
    sys.stdout.buffer.write(head.encode("ascii") + body.encode("utf-8", errors="replace"))


def main():
    if os.environ.get("REQUEST_METHOD") == "POST":
        form = parse_qs(sys.stdin.buffer.read().decode("utf-8", errors="replace"))
        headers = ["Status: 303 See Other", "Location: " + ADDRESS]      # a reload does not send the form again
        language = form.get("lang", [""])[0]
        if "forget" in form:
            headers.append("Set-Cookie: lang=; Path=/; Max-Age=0")
        elif language in GREETINGS:
            headers.append("Set-Cookie: lang=%s; Path=/; Max-Age=3600; SameSite=Lax" % language)
        answer(headers)
        return

    # A cookie comes from the client, so it is checked like any other input.
    language = cookies().get("lang")
    if language is None:
        received = "The request had no <code>lang</code> cookie: the greeting is in English."
    elif language in GREETINGS:
        received = "The request had the cookie <code>lang=%s</code>." % language
    else:
        received = ("The request had the cookie <code>lang=%s</code>, which is not a language of this page: "
                    "the greeting is in English." % html.escape(language))
    answer(["Content-Type: text/html; charset=utf-8"], PAGE % (GREETINGS.get(language, GREETINGS["en"]), received))


main()
