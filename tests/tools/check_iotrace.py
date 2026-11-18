#!/usr/bin/env python3
"""Checks the traces written by iotrace.so against the I/O rule of the subject.

    python3 tests/tools/check_iotrace.py <directory with iotrace.*.log files>

The rule: every read or write on a socket or a pipe goes through the one poll() of the
server. For every traced server process this script verifies that

  1. poll() is always called from the same place in the program;
  2. a socket or a pipe is read, written or accepted on only after the last poll() reported
     that file descriptor ready for it;
  3. at most once between two calls of poll();
  4. nothing else waits: no select(), no sleep();
  5. reading and writing are watched by the same call of poll().

Regular files and the standard streams are not part of the rule (the subject excludes
regular disk files), so their reads and writes are only counted.

Exit status 0 when no trace breaks a rule; 1 otherwise, or when there is nothing to check.
"""
import glob
import os
import sys

POLLIN, POLLOUT, POLLERR, POLLHUP = 1, 4, 8, 16
MAY_READ = POLLIN | POLLHUP | POLLERR
MAY_WRITE = POLLOUT | POLLERR | POLLHUP
SHOWN = 8                               # violations printed per trace


class Trace(object):
    def __init__(self, path):
        self.path = path
        self.violations = []
        self.callers = set()
        self.polls = 0
        self.polls_watching_both = 0
        self.accepts = 0
        self.socket_calls = 0
        self.pipe_calls = 0
        self.file_calls = 0
        self.socket_writes = 0
        self.unknown_rounds = 0         # polls whose list of ready descriptors was cut off

    def fail(self, number, message):
        self.violations.append("line %d: %s" % (number, message))

    def check(self):
        ready = {}                      # fd -> revents of the last poll()
        used = set()                    # fds that had their one call since then
        complete = True                 # False: the last poll() line did not list every ready fd
        with open(self.path) as lines:
            for number, line in enumerate(lines, 1):
                fields = line.split()
                if not fields:
                    continue
                kind = fields[0]
                if kind == "P":
                    self.polls += 1
                    self.callers.add(fields[1])
                    if int(fields[4]) > 0 and int(fields[5]) > 0:
                        self.polls_watching_both += 1
                    ready = {}
                    used = set()
                    complete = True
                    for entry in fields[6:]:
                        if entry == "more":
                            complete = False
                            self.unknown_rounds += 1
                            continue
                        fd, revents = entry.split(":")
                        ready[int(fd)] = int(revents)
                elif kind == "A":
                    self.accepts += 1
                    self.one_call(number, int(fields[1]), "accept", MAY_READ, ready, used, complete)
                elif kind in ("R", "W"):
                    fd, what, name = int(fields[1]), fields[2], fields[4]
                    if what == "F" or what == "O":
                        self.file_calls += 1
                        continue
                    if what == "S":
                        self.socket_calls += 1
                        if kind == "W":
                            self.socket_writes += 1
                    else:
                        self.pipe_calls += 1
                    self.one_call(number, fd, name, MAY_READ if kind == "R" else MAY_WRITE, ready, used, complete)
                elif kind == "C":
                    # The number may come back as a new connection in the same round: that one
                    # was never reported by poll().
                    ready.pop(int(fields[1]), None)
                elif kind == "X":
                    self.fail(number, "%s() waits outside poll()" % fields[1])
        if len(self.callers) > 1:
            self.violations.append("poll() is called from %d places: %s" % (len(self.callers), sorted(self.callers)))
        if self.socket_writes > 0 and self.polls_watching_both == 0:
            self.violations.append("no call of poll() watched reading and writing together")

    def one_call(self, number, fd, name, wanted, ready, used, complete):
        if fd in used:
            self.fail(number, "%s() on fd %d: its second call since the last poll()" % (name, fd))
        elif fd not in ready:
            if complete:
                self.fail(number, "%s() on fd %d, which the last poll() did not report" % (name, fd))
        elif not ready[fd] & wanted:
            self.fail(number, "%s() on fd %d, reported with revents %d only" % (name, fd, ready[fd]))
        used.add(fd)


def main(arguments):
    paths = []
    for argument in arguments:
        if os.path.isdir(argument):
            paths += sorted(glob.glob(os.path.join(argument, "iotrace.*.log")))
        else:
            paths.append(argument)
    if not paths:
        print("no trace to check: was the server started with IOTRACE_DIR and LD_PRELOAD?")
        return 1

    broken = 0
    totals = {"polls": 0, "accepts": 0, "socket_calls": 0, "pipe_calls": 0, "file_calls": 0,
              "polls_watching_both": 0, "unknown_rounds": 0}
    callers = set()
    for path in paths:
        trace = Trace(path)
        trace.check()
        for name in totals:
            totals[name] += getattr(trace, name)
        callers |= trace.callers
        if trace.violations:
            broken += 1
            print("FAIL  %s: %d violation(s)" % (os.path.basename(path), len(trace.violations)))
            for violation in trace.violations[:SHOWN]:
                print("        " + violation)
            if len(trace.violations) > SHOWN:
                print("        ... and %d more" % (len(trace.violations) - SHOWN))

    print("%d server process(es), %d calls of poll() from %d place(s)"
          % (len(paths), totals["polls"], len(callers)))
    print("%d accept(), %d reads and writes on sockets, %d on pipes: each after poll() reported its fd, once per round"
          % (totals["accepts"], totals["socket_calls"], totals["pipe_calls"]))
    print("%d calls of poll() watched reading and writing together; %d reads and writes of regular files (not part of the rule)"
          % (totals["polls_watching_both"], totals["file_calls"]))
    if totals["unknown_rounds"]:
        print("%d round(s) had more ready descriptors than a trace line holds: not checked in full"
              % totals["unknown_rounds"])
    if totals["polls"] == 0:
        print("== nothing was traced")
        return 1
    if broken:
        print("== %d of %d trace(s) break the rule" % (broken, len(paths)))
        return 1
    print("== every trace follows the rule")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
