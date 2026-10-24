#!/usr/bin/env python3
"""Behavioral regression tests; Python is a test dependency, not a shell dependency."""
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

SHELL = str(pathlib.Path(sys.argv.pop(1) if len(sys.argv) > 1 else './mysh').resolve())

class ShellTests(unittest.TestCase):
    def run_shell(self, cmd=None, data=None, cwd=None, env=None, args=()):
        return subprocess.run([SHELL, *args, *(['-c', cmd] if cmd is not None else [])],
                              input=data, text=True, capture_output=True, timeout=10,
                              cwd=cwd, env=env)

    def compare(self, cmd):
        actual = self.run_shell(cmd)
        expected = subprocess.run(['bash', '--noprofile', '--norc', '-c', cmd],
                                  capture_output=True, text=True, timeout=10)
        self.assertEqual((actual.stdout, actual.returncode),
                         (expected.stdout, expected.returncode), (cmd, actual.stderr))

    def test_bash_equivalence(self):
        commands = [
            'echo hello', 'echo -n one two', "printf '<%s>\\n' '' a\"b c\"d",
            r'echo a\ b x\|y', r'''echo "a\tb" 'a\tb' '' ''',
            'echo abc#def # comment', 'echo hi; # comment',
            'false && echo no || echo yes', 'true || echo no && echo yes',
            'false || true && echo yes', 'true && false || echo yes',
            'printf abc | tr a-z A-Z | cat | wc -c', 'yes | head -n 2',
            'false | true', 'true | false', '(echo one; (echo two)) | cat',
            'pwd; (cd /; pwd); pwd', 'pwd; cd / | cat; pwd',
            'echo before; sleep 0.01 & echo after; wait',
            'false && echo no & wait', 'sleep 0.01 & wait %1',
            'false; exit', 'exit 257', 'exit -1',
            'echo hi\n\necho bye\n', '# comment\necho yes',
        ]
        for cmd in commands:
            with self.subTest(cmd=cmd): self.compare(cmd)

    def test_redirections(self):
        with tempfile.TemporaryDirectory() as td:
            result = self.run_shell('> first echo hi > second; echo tail >> second; cat < second; echo visible', cwd=td)
            self.assertEqual(result.stdout, 'hi\ntail\nvisible\n', result.stderr)
            self.assertEqual(pathlib.Path(td, 'first').read_text(), '')
            self.assertEqual(pathlib.Path(td, 'second').read_text(), 'hi\ntail\n')
            result = self.run_shell('(echo a; echo b) > sub; cat < sub | cat', cwd=td)
            self.assertEqual(result.stdout, 'a\nb\n')
            result = self.run_shell('echo no > missing/out; echo restored', cwd=td)
            self.assertEqual(result.stdout, 'restored\n')
            self.assertIn('mysh:', result.stderr)
            self.assertEqual(self.run_shell('cat < nonexistent', cwd=td).returncode, 1)

    def test_invalid_atomic(self):
        invalid = ['echo before; echo $HOME', 'echo before; echo *', 'echo before; echo ~',
                   'echo before; echo hi 2> out', 'echo before; cat << EOF',
                   'echo before; echo x &> out', 'echo before; echo x >| out',
                   'echo before; A=b', 'echo before; if true; then echo x; fi',
                   'echo before; { echo x; }', 'echo before; echo $(pwd)',
                   'echo before; echo `pwd`', 'echo before; echo x |',
                   'echo before; (echo x', 'echo before; > out',
                   'echo before; echo x &&', 'echo before; echo x ;; echo y',
                   'echo before; echo "unterminated', 'echo before; ()',
                   'echo before; echo hi > /dev/tcp/localhost/80']
        for cmd in invalid:
            with self.subTest(cmd=cmd):
                r=self.run_shell(cmd)
                self.assertEqual(r.returncode,2,(cmd,r.stderr))
                self.assertEqual(r.stdout,'')
                self.assertIn('mysh:',r.stderr)

    def test_exit_statuses(self):
        self.assertEqual(self.run_shell('nonexistent_mysh_command').returncode,127)
        self.assertEqual(self.run_shell('/').returncode,126)
        self.assertEqual(self.run_shell("sh -c 'kill -TERM $$'").returncode,143)
        with tempfile.TemporaryDirectory() as td:
            f=pathlib.Path(td,'program');f.write_text('echo should-not-run\n');f.chmod(0o755)
            self.assertEqual(self.run_shell(str(f)).returncode,126)
            f.chmod(0o644)
            self.assertEqual(self.run_shell(str(f)).returncode,126)

    def test_input_mode(self):
        r=self.run_shell(data='echo first\necho "bad\necho forbidden\n')
        self.assertEqual((r.stdout,r.returncode),('first\n',2))
        r=self.run_shell(data="sh -c 'exit 2'\necho continues\n")
        self.assertEqual((r.stdout,r.returncode),('continues\n',0))
        r=self.run_shell(data='echo hello\\\nworld\n')
        self.assertEqual((r.stdout,r.returncode),('helloworld\n',0),r.stderr)
        r=self.run_shell(data='cat\nremaining data\n')
        self.assertEqual(r.stdout,'remaining data\n')
        r=self.run_shell(data='cat &\nwait\necho retained\n')
        self.assertEqual(r.stdout,'retained\n')
        r=self.run_shell(data="printf '<%s>\\n' \\\n x\n")
        self.assertEqual(r.stdout,'<x>\n')

    def test_literal_double_quotes(self):
        r=self.run_shell('echo "$HOME" "`pwd`" "a\\tb"')
        self.assertEqual(r.stdout,'$HOME `pwd` a\\tb\n')

    def test_descriptor_stability(self):
        with tempfile.TemporaryDirectory() as td:
            p=subprocess.Popen([SHELL],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE,text=True,cwd=td)
            try:
                p.stdin.write('echo READY\n');p.stdin.flush()
                self.assertEqual(p.stdout.readline(),'READY\n')
                baseline=len(os.listdir(f'/proc/{p.pid}/fd'))
                for _ in range(120):
                    p.stdin.write('echo data > out; cat < out | cat > out2; sleep 0.001 & wait\n')
                p.stdin.write('echo FINISHED\n');p.stdin.flush()
                self.assertEqual(p.stdout.readline(),'FINISHED\n')
                self.assertEqual(len(os.listdir(f'/proc/{p.pid}/fd')),baseline)
                p.stdin.write('exit\n');p.stdin.flush()
                self.assertEqual(p.wait(timeout=10),0)
            finally:
                if p.poll() is None: p.kill();p.wait()
                p.stdin.close();p.stdout.close();p.stderr.close()

    def test_background(self):
        r=self.run_shell("sh -c 'exit 7' & wait %1")
        self.assertEqual(r.returncode,7,r.stderr)
        r=self.run_shell('sleep 5 & kill -TERM %1; wait %1')
        self.assertEqual(r.returncode,143,r.stderr)
        r=self.run_shell('sleep 0.01 & wait; sleep 0.01 & wait')
        self.assertEqual(r.returncode,0)
        self.assertEqual(r.stderr.count('[1]'),2)
        for cmd in ['fg','bg']:
            self.assertEqual(self.run_shell(cmd).returncode,1)

    def test_environment_and_builtins(self):
        env=dict(os.environ);env.pop('HOME',None)
        self.assertEqual(self.run_shell('cd',env=env).returncode,1)
        self.assertEqual(self.run_shell('cd / /tmp').returncode,2)
        self.assertEqual(self.run_shell('pwd -x').returncode,2)
        self.assertIn('wait',self.run_shell('help').stdout)
        env['MYSH_TEST']='inherited'
        self.assertEqual(self.run_shell('printenv MYSH_TEST',env=env).stdout,'inherited\n')

    def test_debug_modes(self):
        r=self.run_shell('echo a"b c" | cat', args=['--dump-tokens'])
        self.assertIn('WORD [ab c]',r.stdout)
        r=self.run_shell('echo x && (echo y | cat)',args=['--dump-ast'])
        for word in ['AND','SUBSHELL','PIPE','SIMPLE']: self.assertIn(word,r.stdout)

    def test_large_pipeline(self):
        r=self.run_shell('seq 1 100000 | cat | cat | wc -l')
        self.assertEqual(r.stdout.strip(),'100000',r.stderr)
        r=self.run_shell('echo pass'+' | cat'*80)
        self.assertEqual(r.stdout,'pass\n',r.stderr)

if __name__ == '__main__': unittest.main(verbosity=2)
