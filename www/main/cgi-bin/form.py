# POST: reads the body from stdin and lists the fields of the form. A GET shows the form.
import html
import os
import sys
from urllib.parse import parse_qs

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>form.py</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<main>
<h1>Form</h1>
<form method="post" action="form.py">
<label>Name <input type="text" name="name"></label>
<label>Message <input type="text" name="message"></label>
<button type="submit">Send</button>
</form>
<p>Method: <code>%s</code></p>
<p>Body: <code>%s</code></p>
<ul>
%s</ul>
<p><a href="/cgi.html">Back to the CGI page</a></p>
</main>
</body>
</html>
"""

method = os.environ.get("REQUEST_METHOD", "")
body = sys.stdin.buffer.read().decode("utf-8", errors="replace")   # never fails on odd bytes

items = ""
for key, values in sorted(parse_qs(body).items()):
    for value in values:
        items += "<li>%s = %s</li>\n" % (html.escape(key), html.escape(value))

page = PAGE % (html.escape(method), html.escape(body), items)

sys.stdout.buffer.write(b"Content-Type: text/html; charset=utf-8\r\n\r\n")
sys.stdout.buffer.write(page.encode("utf-8"))
