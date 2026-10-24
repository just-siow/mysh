#!/usr/bin/env python3
"""Real terminal semantics through a controlling POSIX pseudoterminal."""
import errno
import os
import pathlib
import pty
import select
import signal
import sys
import time
import unittest

SHELL=str(pathlib.Path(sys.argv.pop(1) if len(sys.argv)>1 else './mysh').resolve())

class TerminalTests(unittest.TestCase):
    def setUp(self):
        self.pid,self.fd=pty.fork()
        if not self.pid: os.execv(SHELL,[SHELL])
        self.pending=b''
        self.expect(b'mysh$ ')

    def tearDown(self):
        try: os.kill(self.pid,signal.SIGKILL)
        except ProcessLookupError: pass
        try: os.waitpid(self.pid,0)
        except ChildProcessError: pass
        os.close(self.fd)

    def send(self,text): os.write(self.fd,text if isinstance(text,bytes) else text.encode())

    def expect(self,needle,timeout=5):
        until=time.monotonic()+timeout
        while needle not in self.pending:
            left=until-time.monotonic()
            if left <= 0:
                state=pathlib.Path(f'/proc/{self.pid}/status').read_text()
                wait=pathlib.Path(f'/proc/{self.pid}/wchan').read_text()
                self.fail(f'timeout: {self.pending!r}; wchan={wait}; {state}')
            if select.select([self.fd],[],[],left)[0]:
                try: chunk=os.read(self.fd,65536)
                except OSError as e:
                    if e.errno==errno.EIO: self.fail('shell exited: '+repr(self.pending))
                    raise
                self.assertTrue(chunk,repr(self.pending));self.pending+=chunk
        end=self.pending.index(needle)+len(needle)
        result=self.pending[:end];self.pending=self.pending[end:]
        return result

    def command(self,text):
        self.send(text+'\n');return self.expect(b'mysh$ ')

    def test_stop_bg_fg_interrupt(self):
        self.send('sleep 20 | cat\n');time.sleep(.15);self.send(b'\x1a')
        output=self.expect(b'mysh$ ');self.assertIn(b'Stopped',output)
        self.assertIn(b'Stopped',self.command('jobs'))
        self.command('bg %+')
        self.assertIn(b'Running',self.command('jobs'))
        self.send('fg %+\n');time.sleep(.15);self.send(b'\x03')
        self.expect(b'mysh$ ')
        self.assertNotIn(b'Running',self.command('jobs'))
        self.assertIn(b'alive\r\n',self.command('echo alive'))

    def test_prompt_signals_and_syntax(self):
        for control in [b'\x03',b'\x1a']:
            self.send(control);self.expect(b'mysh$ ')
        self.assertIn(b'mysh: syntax:',self.command('echo x |'))
        self.assertIn(b'fine\r\n',self.command('echo fine'))

    def test_background_reader(self):
        self.command('cat &');time.sleep(.15)
        self.assertIn(b'Stopped',self.command('jobs'))
        self.send('fg\n');time.sleep(.1);self.send('terminal-input\n')
        self.expect(b'terminal-input\r\n');self.send(b'\x04')
        self.expect(b'mysh$ ')

    def test_continuation(self):
        self.send('echo hello\\\n');self.expect(b'> ')
        self.send('world\n');self.assertIn(b'helloworld\r\n',self.expect(b'mysh$ '))
        self.send('echo "first\n');self.expect(b'> ')
        self.send('second"\n');self.assertIn(b'first\r\nsecond\r\n',self.expect(b'mysh$ '))

    def test_markers_and_reuse(self):
        self.command('sleep 20 &');self.command('sleep 20 &')
        out=self.command('jobs');self.assertIn(b'[2]+',out);self.assertIn(b'[1]-',out)
        self.command('kill -TERM %- %+');self.command('wait')
        out=self.command('sleep 20 &');self.assertIn(b'[1]',out)
        self.command('kill %1');self.command('wait')

    def test_exit_warning(self):
        self.send('sleep 20\n');time.sleep(.1);self.send(b'\x1a');self.expect(b'mysh$ ')
        self.assertIn(b'stopped jobs',self.command('exit'))
        self.send('exit 7\n')
        until=time.monotonic()+5
        while time.monotonic()<until:
            pid,status=os.waitpid(self.pid,os.WNOHANG)
            if pid:
                self.assertEqual(os.waitstatus_to_exitcode(status),7);return
            time.sleep(.02)
        self.fail('second exit did not finish')

    def test_idle_reaping(self):
        self.command('sleep 0.05 &');time.sleep(.4)
        children=pathlib.Path(f'/proc/{self.pid}/task/{self.pid}/children').read_text().strip()
        self.assertEqual(children,'','background zombie remained')
        self.assertIn(b'Done',self.command('echo tick'))

if __name__=='__main__': unittest.main(verbosity=2)
