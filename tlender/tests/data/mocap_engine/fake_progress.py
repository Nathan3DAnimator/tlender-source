"""A fake exmr_batch for `tlender_tests mocap-progress`: the events RGB MoCap's ExMR batch emits (measured on the user's
PC, 20/11/2026), faster. Each phase: batch_item_start, one "0/N" progress (the model loading; ExMR says nothing more),
complete. One of them counts (as `track` does) so the test sees a counted fraction too."""
import json
import sys
import time


def emit(kind, **v):
    print('@@MOCAP@@' + json.dumps({'type': kind, **v}), flush=True)


time.sleep(0.4)  # the process imports PyTorch
for stage, phase in (('exmr_preprocess', 'exmr_preprocess'), ('exmr_features', 'body'), ('exmr_features', 'hand'), ('exmr', 'exmr')):
    emit('batch_item_start', stage=stage, phase=phase, index=1, count=1, project='p')
    emit('progress', phase=f'{phase}:1:ExMR', current=0, total=30, message='ExMR: ' + phase)
    if stage == 'exmr_preprocess':
        for i in range(1, 31):
            time.sleep(0.04)
            emit('progress', phase=f'{phase}:1:ExMR', current=i, total=30, message='ExMR: ' + phase)
    else:
        time.sleep(0.5)
    emit('complete', stage=stage, cached=False, elapsed=0.5, output='x', batch_inner=True)
emit('complete', stage='exmr_batch', cached=False, elapsed=3, output='x')
sys.exit(0)
