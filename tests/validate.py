#!/usr/bin/env python3
"""Reproducible full verification; saves the actual command output to a log."""
import datetime
import pathlib
import re
import shutil
import subprocess
import tempfile

ROOT=pathlib.Path(__file__).resolve().parent.parent
LOG=ROOT/'validation-results.txt'

def main():
    clang=shutil.which('clang') or shutil.which('clang-18')
    if not clang: raise SystemExit('Install clang or clang-18 to run both compiler checks.')
    for tool in ['gcc','make','valgrind','python3']:
        if not shutil.which(tool): raise SystemExit('Required verification tool: '+tool)
    with LOG.open('w') as log:
        log.write('mysh validation: '+datetime.datetime.now(datetime.timezone.utc).isoformat()+'\n')
        def run(args, expected=0, timeout=90, stdin=None):
            print('RUN', ' '.join(map(str,args)),flush=True)
            log.write('\n$ '+' '.join(map(str,args))+'\n');log.flush()
            result=subprocess.run(args,cwd=ROOT,input=stdin,text=True,
                                  stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=timeout)
            log.write(result.stdout);log.write(f'EXIT: {result.returncode}\n');log.flush()
            if result.returncode!=expected:
                print(result.stdout);raise RuntimeError(f'Unexpected status {result.returncode}')
            return result.stdout
        for compiler in ['gcc',clang]:
            run([compiler,'--version'])
            run(['make','clean'])
            out=run(['make',f'CC={compiler}'])
            if re.search(r'\bwarning:',out,re.I): raise RuntimeError('Compiler warning')
            run(['make','test','test-pty'])
        source=[str(p.relative_to(ROOT)) for p in sorted((ROOT/'src').glob('*.c'))]
        out=run([clang,'--analyze','-D_POSIX_C_SOURCE=200809L','-std=c23',
                 '-Wall','-Wextra','-Xanalyzer','-analyzer-output=text',*source])
        if 'warning:' in out: raise RuntimeError('Static analyzer warning')
        run(['make','debug','CC=gcc'])
        run(['make','test','test-pty'])
        run(['make','clean'])
        run(['make','CC=gcc'])
        run(['python3','tests/repeat_pty.py','20'])
        with tempfile.TemporaryDirectory(prefix='mysh-valgrind-') as td:
            scenarios=[
                ('echo hi | cat; (cd /; pwd); sleep 0.01 & wait',0),
                (f'echo hi > {td}/out; cat < {td}/out | cat; echo restored',0),
                ('echo before; echo x |',2),
                ('echo hello > /definitely-missing-mysh/out',1),
                ('nonexistent_mysh_command',127),
                ("sh -c 'exit 7' & wait %1",7),
            ]
            for command,status in scenarios:
                out=run(['valgrind','--leak-check=full','--track-fds=yes',
                         '--errors-for-leak-kinds=definite,indirect,possible',
                         '--error-exitcode=99','./mysh','-c',command],status)
                summaries=re.findall(r'ERROR SUMMARY: (\d+) errors',out)
                if not summaries or any(int(x) for x in summaries): raise RuntimeError('Valgrind error')
                for lost in re.findall(r'(?:definitely|indirectly|possibly) lost:\s*([\d,]+) bytes',out):
                    if int(lost.replace(',','')): raise RuntimeError('Lost heap blocks')
                for total,std in re.findall(r'FILE DESCRIPTORS: (\d+) open \((\d+) std\)',out):
                    if total!=std: raise RuntimeError('Leaked file descriptor')
        log.write('\nPASS: GCC, Clang C23, functional tests, PTY tests, static analysis, ASan/UBSan, Valgrind.\n')
    print('PASS. Full evidence:',LOG)

if __name__=='__main__': main()
