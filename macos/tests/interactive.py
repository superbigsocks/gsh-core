#!/usr/bin/env python3
"""Drives build/gsh through a pseudo-terminal like a user would.

Usage: python3 macos/tests/interactive.py [path/to/gsh] [--backend zsh|native]
"""
import os, pty, select, sys, time, re

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
exe = sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith('--') else os.path.join(ROOT, 'build', 'gsh')
extra = [a for a in sys.argv[1:] if a.startswith('--') or a in ('zsh', 'native')]
failures = 0

pid, fd = pty.fork()
if pid == 0:
    os.environ['TERM'] = 'xterm-256color'
    os.execv(exe, [exe] + extra)

buffer = b''
def read_until(pattern, timeout=8):
    global buffer
    deadline = time.time() + timeout
    regex = re.compile(pattern.encode() if isinstance(pattern, str) else pattern)
    while True:
        match = regex.search(buffer)
        if match:
            text = buffer[:match.end()]
            buffer = buffer[match.end():]
            return text.decode(errors='replace')
        remaining = deadline - time.time()
        if remaining <= 0:
            raise TimeoutError('waiting for %r; got %r' % (pattern, buffer[-400:]))
        ready, _, _ = select.select([fd], [], [], remaining)
        if ready:
            try:
                data = os.read(fd, 65536)
            except OSError:
                data = b''
            if not data:
                raise EOFError('gsh exited; got %r' % buffer[-400:])
            buffer += data

ANSI = re.compile(rb'\x1b\[[0-9;?]*[A-Za-z]|\x1b\][^\x07]*\x07')

def wait_prompt(prompt=b'gsh> ', timeout=10):
    """Waits until gsh is idle at a prompt; returns the visible output."""
    global buffer
    deadline = time.time() + timeout
    while True:
        ready, _, _ = select.select([fd], [], [], 0.4)
        if ready:
            try:
                data = os.read(fd, 65536)
            except OSError:
                data = b''
            if not data:
                raise EOFError('gsh exited; got %r' % buffer[-400:])
            buffer += data
        else:
            plain = ANSI.sub(b'', buffer).replace(b'\r', b'\n')
            if plain.rstrip().endswith(prompt.rstrip()):
                text, buffer = plain.decode(errors='replace'), b''
                return text
        if time.time() > deadline:
            raise TimeoutError('waiting for prompt; got %r' % buffer[-400:])

def pause(seconds):
    """Waits while still reading output, as a real terminal would."""
    global buffer
    deadline = time.time() + seconds
    while time.time() < deadline:
        ready, _, _ = select.select([fd], [], [], max(0, deadline - time.time()))
        if ready:
            try:
                buffer += os.read(fd, 65536)
            except OSError:
                return

def send(text):
    os.write(fd, text.encode())

def check(name, condition, detail=''):
    global failures
    print(('ok   ' if condition else 'FAIL ') + name + ('' if condition else ': ' + detail))
    if not condition:
        failures += 1

PROMPT = r'gsh> '
wait_prompt()
send('echo hello $((6*7))\r')
out = wait_prompt()
check('runs a command', 'hello 42' in out, out)
after = out.rsplit('echo hello $((6*7))', 1)[-1]
check('zsh does not echo the command back', 'echo' not in after and 'hello 42' in after, out)

send('cd /usr && pwd\r')
out = wait_prompt()
check('cd persists', '/usr' in out, out)

send('sleep 30\r')
pause(1.5)
start = time.time()
send('\x03')
out = wait_prompt()
check('Ctrl+C interrupts the running program', time.time() - start < 5, out)
send('status\r')
out = wait_prompt()
check('status after interrupt is 130', '130' in out, out)

send('read -r answer; echo "got:$answer"\r')
pause(1.0)
send('typed text\r')
out = wait_prompt()
check('programs read keyboard input', 'got:typed text' in out, out)

send('ech\t')
pause(0.5)
send('o completed\r')
out = wait_prompt()
check('completes command names from zsh', 'completed' in out, out)

send('ls -d /usr/bi\t')
pause(0.5)
send('\r')
out = wait_prompt()
check('completes paths', '/usr/bin' in out, out)

send('if true; then\r')
wait_prompt(b'> ')
send('echo inside\r')
wait_prompt(b'> ')
send('fi\r')
out = wait_prompt()
check('continuation lines', 'inside' in out, out)

send('echo recall-$((1+1))\r')
wait_prompt()
send('ec')
send('\x1b[A')  # history up replaces the draft
send('\r')
out = wait_prompt()
check('history recall', out.count('recall-2') >= 1 and 'recall-$((1+1))' in out, out)

send('gsh pwd\r')
out = wait_prompt()
check('gsh prefix runs native commands', '/usr' in out, out)

send('alias hi="echo zsh-alias"\r')
wait_prompt()
send('hi\r')
out = wait_prompt()
check('zsh owns aliases', 'zsh-alias' in out, out)

send('false\r')
wait_prompt()
send('echo $?\r')
out = wait_prompt()
check('$? survives the prompt hook', '1' in out.split('echo $?')[-1], out)

send('stty size\r')
out = wait_prompt()
check('pty has a window size', re.search(r'\d+ \d+', out) is not None, out)

send('exit 5\r')
try:
    while True:
        read_until('$a', timeout=3)
except (EOFError, TimeoutError):
    pass
_, status = os.waitpid(pid, 0)
check('exit status', os.WIFEXITED(status) and os.WEXITSTATUS(status) == 5, str(status))
print('%d failure(s)' % failures)
sys.exit(1 if failures else 0)
