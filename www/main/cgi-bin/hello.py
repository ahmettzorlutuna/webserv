# GET: greets the "name" of the query string (hello.py?name=Ali) and shows the raw query.
import html
import os
import sys
from urllib.parse import parse_qs

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>hello.py</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<main>
<h1>Hello, %s!</h1>
<p>Query: <code>%s</code></p>
<p><a href="/cgi.html">Back to the CGI page</a></p>
</main>
</body>
</html>
"""

query = os.environ.get("QUERY_STRING", "")
name = parse_qs(query).get("name", ["world"])[0]

page = PAGE % (html.escape(name), html.escape(query))

sys.stdout.buffer.write(b"Content-Type: text/html; charset=utf-8\r\n\r\n")
sys.stdout.buffer.write(page.encode("utf-8"))
