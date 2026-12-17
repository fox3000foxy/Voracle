#!/usr/bin/env python3
"""Stage an edition in an isolated source copy; never modify the original checkout."""
import argparse, hashlib, json, shutil, subprocess
from pathlib import Path
import tempfile
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('resources',type=Path)
p.add_argument('destination',type=Path)
a=p.parse_args()
src=Path(__file__).resolve().parents[1]
r=a.resources.resolve()
dest=a.destination.resolve()
if dest.exists() or src in dest.parents:
    p.error('Destination must be new and outside the source checkout')
catalog=json.loads((r/'voice-catalog.json').read_text())
voices=catalog['voices']
assert catalog['schema_version']==1 and voices
assert sorted(v['speaker'] for v in voices)==list(range(len(voices)))
assert len({v['id'] for v in voices})==len(voices)
assert catalog['default_voice'] in {v['id'] for v in voices}
assert all(-12<=v['pitch']<=12 for v in voices)
title=(r/'title.txt').read_text().strip()
assert title and '\n' not in title
weights=r/'models'
names=['phone.weights','pitch.weights']
if (weights/'vocoder-shared-v1.weights').is_file():
    names+=['vocoder-shared-v1.weights']+[f'speaker-{i}.weights' for i in range(len(voices))]
else:
    names += [f'vocoder-{i}.weights' for i in range(len(voices))]
for name in names:
    assert (weights/name).is_file(), name
for name in ['icon.png','icon.ico']:
    assert (r/name).is_file(),name
dest.mkdir(parents=True)
# Copy tracked working-tree files only, not Git metadata, build caches or ignored assets.
for name in subprocess.check_output(['git','-C',str(src),'ls-files','-z']).decode().strip('\0').split('\0'):
    target=dest/name
    target.parent.mkdir(parents=True,exist_ok=True)
    shutil.copy2(src/name,target)
assets=dest/'android/app/src/main/assets'
shutil.copy2(r/'voice-catalog.json',assets/'voice-catalog.json')
(assets/'edition-title.txt').write_text(title+'\n')
models=assets/'beatrice-native'
models.mkdir(exist_ok=True)
manifest={}
for name in names:
    shutil.copy2(weights/name,models/name)
    manifest[name]=hashlib.sha256((models/name).read_bytes()).hexdigest()
(models/'manifest.json').write_text(json.dumps(manifest,sort_keys=True))
shutil.copy2(r/'icon.png',dest/'android/app/src/main/res/drawable-nodpi/voracle_public.png')
shutil.copy2(r/'icon.ico',dest/'desktop/voracle.ico')
from xml.sax.saxutils import escape
(dest/'android/app/src/main/res/values').mkdir(exist_ok=True)
(dest/'android/app/src/main/res/values/strings.xml').write_text('<resources><string name="app_name">'+escape(title.replace("'","\\'"))+'</string></resources>\n')
print(dest)
