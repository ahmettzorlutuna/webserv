# POST: reads the body from stdin and lists the fields of the form. A GET shows the form.
import html
import os
import sys
from urllib.parse import parse_qs

method = os.environ.get("REQUEST_METHOD", "")
body = sys.stdin.buffer.read().decode("utf-8", errors="replace")   # never fails on odd bytes

items = ""
for key, values in sorted(parse_qs(body).items()):
    for value in values:
        items += "<li>%s = %s</li>" % (html.escape(key), html.escape(value))

page = ("<html><body><h1>Form</h1>"
        "<form method=\"post\" action=\"form.py\">"
        "<input name=\"name\"> <input name=\"message\"> <button>Send</button></form>"
        "<p>Method: %s</p><p>Body: %s</p><ul>%s</ul></body></html>") % (
    html.escape(method), html.escape(body), items)

sys.stdout.buffer.write(b"Content-Type: text/html; charset=utf-8\r\n\r\n")
sys.stdout.buffer.write(page.encode("utf-8"))
