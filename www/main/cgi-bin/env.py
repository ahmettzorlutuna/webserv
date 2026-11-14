# Lists the environment variables the server gave to the script, sorted. Plain text, so
# nothing the client sent can turn into HTML.
import os
import sys

lines = ["%s=%s" % (name, value) for name, value in sorted(os.environ.items())]

sys.stdout.buffer.write(b"Content-Type: text/plain; charset=utf-8\r\n\r\n")
sys.stdout.buffer.write(("\n".join(lines) + "\n").encode("utf-8"))
