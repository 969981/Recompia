# SPDX-License-Identifier: GPL-3.0-or-later
"""What the edit scripts of this folder share: they change the generated sources of main, and one script serves both game versions.

A script is written with the addresses and values of 3.0.0. What 2.0.1a has instead stands in the script's own table and beside the
value, never in a second script:

    lift = Lift(__file__, sys.argv[1], [
        # 3.0.0 first and last address, the first one's address in 2.0.1a
        (0x476708, 0x477d18, 0x42b188),
    ])
    lift.change(0x476708, "L_7100476e60:", "L_7100476e60: if (visitor) goto L_7100477d18;\\n ")
    offset = lift.v(56, 48)
    lift.save()

A row covers a stretch of code that moved as one piece, so one row does for a function whose length did not change. Every code address
in a text a script hands over (f_7100..., L_7100..., 0x7100...ULL) goes through the table. The function is found by its address,
whichever file it is in.

Whatever does not fit stops the build with the script's name: an address without a row, a function or a text that is not there exactly
once, a version of the game this file does not know. Nothing is written before save().
"""
import os
import re
import sys

BASE = 0x7100000000
# where main's code ends, as module_main.cpp ends with it -> the version
ENDS = {0x7102749480: 201, 0x710288f600: 300}
CODE = re.compile(r'(?<![0-9a-f])71[0-9a-f]{8}(?![0-9a-f])')
FUNCTION = r'void f_(71[0-9a-f]{8})\(Ctx \*__restrict c\) \{'


class Only(int):
    """The address of a function that only one version has, in v(): it has no row."""


class Lift:
    def __init__(self, script, root, moved):
        self.script, self.root, self.moved = os.path.basename(script), root, moved
        with open(os.path.join(root, 'module_main.cpp'), 'rb') as f:
            f.seek(-400, os.SEEK_END)
            end = re.search(rb'"main", 0u, 0x[0-9a-f]+ULL, (0x[0-9a-f]+)ULL', f.read())
        self.version = ENDS.get(int(end[1], 16)) if end else None
        if not self.version:
            self.stop('this is not the generated main of a game version it knows')
        self.raw, self.text = {}, {}        # file -> its bytes as read, its text (\n) with the changes
        self.first = []                     # (address of its first function, file), in address order
        for name in os.listdir(root):
            if re.fullmatch(r'c_\w+\.cpp', name):
                with open(os.path.join(root, name), 'rb') as f:
                    head = re.search(FUNCTION.encode(), f.read(20000))
                if head:
                    self.first.append((int(head[1], 16), name))
        self.first.sort()

    def stop(self, why):
        sys.exit('%s: %s' % (self.script, why))

    def v(self, v300, v201):
        return v300 if self.version == 300 else v201

    def address(self, a):
        """An address of main in 3.0.0 (offset) -> in the version at hand."""
        if isinstance(a, Only):
            return a
        for first, last, old in self.moved:
            if first <= a <= last:
                return a if self.version == 300 else a - first + old
        self.stop('no row for the address %x' % a)

    def t(self, text):
        """A text with 3.0.0's code addresses -> with those of the version at hand. Data addresses go through v()."""
        def one(m):
            a = int(m[0], 16) - BASE
            return m[0] if a >= max(ENDS) - BASE else '%x' % (BASE + self.address(a))
        return CODE.sub(one, text)

    def file(self, function):
        """The file with the function (3.0.0 offset), read."""
        a = BASE + self.address(function)
        name = next((n for first, n in reversed(self.first) if first <= a), None)
        if name and name not in self.text:
            with open(os.path.join(self.root, name), 'rb') as f:
                self.raw[name] = f.read()
            self.text[name] = self.raw[name].decode().replace('\r\n', '\n')
        if not name or self.text[name].count(self.head(function)) != 1:
            self.stop('the function %x of %s is not there once' % (a - BASE, '3.0.0' if self.version == 300 else '2.0.1a'))
        return name

    def head(self, function):
        return 'void f_%x(Ctx *__restrict c) {' % (BASE + self.address(function))

    def span(self, function):
        text = self.text[self.file(function)]
        start = text.index(self.head(function))
        return start, text.index('\n}\n', start)

    def body(self, function):
        """The function's text, from `void` to its last statement."""
        start, end = self.span(function)
        return self.text[self.file(function)][start:end]

    def set(self, function, body):
        start, end = self.span(function)
        name = self.file(function)
        self.text[name] = self.text[name][:start] + body + self.text[name][end:]

    def once(self, function, *texts):
        """Each text has to be in the function exactly once."""
        body = self.body(function)
        for text in texts:
            if body.count(self.t(text)) != 1:
                self.stop('in the function %x this is there %d times instead of once: %s'
                          % (self.address(function), body.count(self.t(text)), self.t(text)[:300]))

    def change(self, function, old, new, line=None):
        """Puts new in the place of old, which has to be in the function exactly once; with `line`, once in the one line that has that
        text. A line is best named by the return address of its call: which registers the call saves and loads again differs."""
        old, new = self.t(old), self.t(new)
        body = place = self.body(function)
        if line:
            self.once(function, line)
            place = next(x for x in body.split('\n') if self.t(line) in x)
        if old in new and new in place:
            self.stop('it was run on this copy before')
        if place.count(old) != 1:
            self.stop('in the function %x this is there %d times instead of once: %s'
                      % (self.address(function), place.count(old), old[:300]))
        self.set(function, body.replace(place, place.replace(old, new)))

    def cut(self, function, start, end, has, new):
        """Puts new in the place of everything from `start` up to `end` (which stays). Each text of `has` has to be in that piece, in
        this order, so a piece the game has changed is not thrown away unseen."""
        self.once(function, start)
        start, end, body = self.t(start), self.t(end), self.body(function)
        first = body.index(start)
        last = body.find(end, first)
        at = first
        for text in has:
            at = body.find(self.t(text), at, last) + 1
            if not at:
                break
        if last < 0 or not at:
            self.stop('the function %x does not have the piece from %s to %s as expected' % (self.address(function), start, end))
        self.set(function, body[:first] + self.t(new) + body[last:])

    def after(self, function, line, text):
        """Puts text behind the one line of the function that has `line` in it."""
        self.once(function, line)
        lines = self.body(function).split('\n')
        at = next(i for i, x in enumerate(lines) if self.t(line) in x)
        lines[at] += self.t(text)
        self.set(function, '\n'.join(lines))

    def enter(self, function, text):
        """Puts text at the start of the function."""
        self.set(function, self.body(function).replace(self.head(function), self.head(function) + self.t(text), 1))

    def before(self, function, text):
        """Puts text (declarations) in front of the function."""
        start, _ = self.span(function)
        name = self.file(function)
        start = self.text[name].rfind('\n', 0, start) + 1
        self.text[name] = self.text[name][:start] + text + self.text[name][start:]

    def top(self, functions, text):
        """Puts text at the top of each file with one of the functions, once per file, behind the includes it needs."""
        for name in dict.fromkeys(self.file(f) for f in functions):
            code = self.text[name]
            last = code.rfind('#include ')
            at = code.index('\n', last) + 1 if last >= 0 else 0
            self.text[name] = code[:at] + text + code[at:]

    def save(self):
        changed = []
        for name, text in self.text.items():
            data = (text.replace('\n', '\r\n') if b'\r\n' in self.raw[name] else text).encode()
            if data != self.raw[name]:
                with open(os.path.join(self.root, name), 'wb') as f:
                    f.write(data)
                changed.append(name)
        print('%s: %s' % (self.script, ', '.join(sorted(changed))))
