"""Stand-in worker for `tlender_tests mocap-engine`: speaks RGB MoCap's protocol (@@MOCAP@@ + JSON lines).
    fake_worker.py echo <args...>   one "complete" event whose output is the arguments joined by |
    fake_worker.py steps <n>        n progress events, a plain line, an info, then complete
    fake_worker.py fail             a failed event and exit code 3
    fake_worker.py sleep            prints one progress and sleeps 60 s (the test cancels it)
"""
import json
import sys
import time


def emit(kind, **v):
    print('@@MOCAP@@' + json.dumps(dict(type=kind, **v), ensure_ascii=False), flush=True)


mode = sys.argv[1] if len(sys.argv) > 1 else ''
if mode == 'echo':
    emit('complete', stage='echo', output='|'.join(sys.argv[2:]))
elif mode == 'steps':
    n = int(sys.argv[2])
    for i in range(n):
        emit('progress', stage='steps', current=i + 1, total=n, message=f'passo {i + 1}')
    print('uma linha comum', flush=True)
    sys.stdout.write('barra 10%\rbarra 100%\n')
    emit('info', message='informação')
    emit('complete', stage='steps', output='feito')
elif mode == 'fail':
    print('Traceback (most recent call last):', flush=True)
    emit('failed', stage='fail', message='falhou de propósito')
    sys.exit(3)
elif mode == 'sleep':
    emit('progress', stage='sleep', current=0, total=0, message='esperando')
    time.sleep(60)
