#!/usr/bin/env python3
import re
from testar import ROOT, OUT, Server, apps, check, trace_invariants

paths = sorted((ROOT/'cenarios/misto').glob('*.csv')) + sorted((ROOT/'cenarios/cpu').glob('*.csv'))
for tool in ['helgrind', 'memcheck']:
    options = ['valgrind', '--tool=' + tool, '--error-exitcode=99']
    if tool == 'helgrind':
        options += ['--suppressions=tests/glibc-helgrind.supp']
    if tool == 'memcheck':
        options += ['--leak-check=full', '--show-leak-kinds=all', '--errors-for-leak-kinds=definite,indirect']
    instance = Server('valgrind-' + tool, sched='MLFQ', vm='CLOCK', cores=4, prefix=options)
    try:
        text = apps(instance, paths, 'valgrind-' + tool)
        check(trace_invariants(text, 4, 'MLFQ') >= 2, 'Nao houve concorrencia')
    finally:
        text = instance.stop(validate=False)
    check(instance.process.returncode == 0, text[-5000:])
    check('ERROR SUMMARY: 0 errors' in text, text[-5000:])
    check('[SHUTDOWN] all threads joined' in text, 'Faltam joins')
    if tool == 'memcheck':
        check('All heap blocks were freed' in text or
              re.search(r'definitely lost: 0 bytes', text), text[-4000:])
    print('OK', tool, flush=True)
(OUT/'analise.txt').write_text('Helgrind: 0 erros detetados no simulador; supressao restrita ao sinal interno de cond_timedwait da glibc.\nMemcheck: 0 erros; sem memoria perdida.\n')
