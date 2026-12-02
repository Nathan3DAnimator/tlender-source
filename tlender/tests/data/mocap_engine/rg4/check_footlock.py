"""RGB MoCap's own reader on the contact edits Tlender wrote (tlender_tests mocap-rg4):

    <python> -I check_footlock.py <RGB MoCap code folder> <project> <base>

Prints the ranges read_edit gets ("ranges=[...]") and the revision, or "error: ..." when its reader refuses them.
"""
import json
import sys
from pathlib import Path

sys.path.insert(0, sys.argv[1])
from mocap.foot_contacts import read_edit, contact_revision  # noqa: E402

project, base = Path(sys.argv[2]), sys.argv[3]
report = json.loads((project / f'corrected_{base}_correction.json').read_text(encoding='utf-8'))
sources = json.loads((project / f'corrected_{base}_sources.json').read_text(encoding='utf-8'))
context = {'frames': int(report['frames']), 'fps': float(report['fps']), 'sources': sources}
try:
    ranges, revision, warning = read_edit(project, base, context)
except Exception as error:  # the reader refuses
    print('error: ' + str(error))
    sys.exit(0)
print('ranges=' + json.dumps(ranges))
print('revision=' + str(revision))
print('warning=' + warning)
print('saved_revision=' + str(contact_revision(project, base)))
