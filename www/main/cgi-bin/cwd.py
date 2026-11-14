# Proves the script runs in its own directory: data.txt is opened by a relative path.
# From any other directory open() fails, the script crashes and the answer is a 502.
import os
import sys

with open("data.txt", "rb") as data:
    content = data.read().decode("utf-8", errors="replace")

text = "directory: %s\ndata.txt: %s" % (os.path.basename(os.getcwd()), content)

sys.stdout.buffer.write(b"Content-Type: text/plain; charset=utf-8\r\n\r\n")
sys.stdout.buffer.write(text.encode("utf-8"))
