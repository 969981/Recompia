# SPDX-License-Identifier: GPL-3.0-or-later
"""What the edit scripts of this folder share: they change the generated sources of main (game version 3.0.0).

    lift = Lift(__file__, sys.argv[1])
    lift.change(0x476708, "L_7100476e60:", "L_7100476e60: if (visitor) goto L_7100477d18;\\n ")
    lift.save()

A function is named by its address in main, whichever file it is in. Whatever does not fit stops the build with the script's name: a
function or a text that is not there exactly once, another version of the game. Nothing is written before save().
"""
import os
import re
import sys

BASE = 0x7100000000
END = 0x710288f600       # where the code of 3.0.0's main ends, as module_main.cpp ends with it
FUNCTION = r'void f_(71[0-9a-f]{8})\(Ctx \*__restrict c\) \{'


class Lift:
    def __init__(self, script, root):
        self.script, self.root = os.path.basename(script), root
        with open(os.path.join(root, 'module_main.cpp'), 'rb') as f:
            f.seek(-400, os.SEEK_END)
            end = re.search(rb'"main", 0u, 0x[0-9a-f]+ULL, (0x[0-9a-f]+)ULL', f.read())
        if not end or int(end[1], 16) != END:
            self.stop('this is not the generated main of game version 3.0.0')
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

    def file(self, function):
        """The file with the function, read."""
        a = BASE + function
        name = next((n for first, n in reversed(self.first) if first <= a), None)
        if name and name not in self.text:
            with open(os.path.join(self.root, name), 'rb') as f:
                self.raw[name] = f.read()
            self.text[name] = self.raw[name].decode().replace('\r\n', '\n')
        if not name or self.text[name].count(self.head(function)) != 1:
            self.stop('the function %x is not there once' % function)
        return name

    def head(self, function):
        return 'void f_%x(Ctx *__restrict c) {' % (BASE + function)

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
            if body.count(text) != 1:
                self.stop('in the function %x this is there %d times instead of once: %s'
                          % (function, body.count(text), text[:300]))

    def change(self, function, old, new, line=None):
        """Puts new in the place of old, which has to be in the function exactly once; with `line`, once in the one line that has that
        text. A line is best named by the return address of its call: which registers the call saves and loads again differs."""
        body = place = self.body(function)
        if line:
            self.once(function, line)
            place = next(x for x in body.split('\n') if line in x)
        if old in new and new in place:
            self.stop('it was run on this copy before')
        if place.count(old) != 1:
            self.stop('in the function %x this is there %d times instead of once: %s'
                      % (function, place.count(old), old[:300]))
        self.set(function, body.replace(place, place.replace(old, new)))

    def cut(self, function, start, end, has, new):
        """Puts new in the place of everything from `start` up to `end` (which stays). Each text of `has` has to be in that piece, in
        this order, so a piece the game has changed is not thrown away unseen."""
        self.once(function, start)
        body = self.body(function)
        first = body.index(start)
        last = body.find(end, first)
        at = first
        for text in has:
            at = body.find(text, at, last) + 1
            if not at:
                break
        if last < 0 or not at:
            self.stop('the function %x does not have the piece from %s to %s as expected' % (function, start, end))
        self.set(function, body[:first] + new + body[last:])

    def after(self, function, line, text):
        """Puts text behind the one line of the function that has `line` in it."""
        self.once(function, line)
        lines = self.body(function).split('\n')
        at = next(i for i, x in enumerate(lines) if line in x)
        lines[at] += text
        self.set(function, '\n'.join(lines))

    def enter(self, function, text):
        """Puts text at the start of the function."""
        self.set(function, self.body(function).replace(self.head(function), self.head(function) + text, 1))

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

    def declared(self, name):
        """Every function of ours that the file calls has to be declared above its first call. Else only the compiler finds out, which
        needs a whole Set up."""
        text = self.text[name]
        for function in sorted(set(re.findall(r'\bpkp_\w+(?=\()', text))):
            first = re.search(r'\b%s\(' % function, text).start()
            if not re.search(r'(?:\b(?:void|bool|int|unsigned|float|double|char|u?int\d+_t)|\*)\s*\Z', text[max(0, first - 40):first]):
                self.stop('%s calls %s without a declaration: add the edited function to the list for top()' % (name, function))

    def save(self):
        for name in self.text:
            self.declared(name)
        changed = []
        for name, text in self.text.items():
            data = (text.replace('\n', '\r\n') if b'\r\n' in self.raw[name] else text).encode()
            if data != self.raw[name]:
                with open(os.path.join(self.root, name), 'wb') as f:
                    f.write(data)
                changed.append(name)
        print('%s: %s' % (self.script, ', '.join(sorted(changed))))
