import hashlib, json, pathlib, sys
source = pathlib.Path(sys.argv[1])
dest = pathlib.Path(sys.argv[2])
dest.mkdir(parents=True, exist_ok=True)
catalog = json.loads((source / 'voices.json').read_text())
manifest = {}
for item in list(catalog['models'].values()) + [v['embedding'] for v in catalog['voices']]:
    path = source / item['asset']
    name = item['asset'] if item['asset'].startswith('voices/') else path.name
    parts = []
    digest = hashlib.sha256()
    size = 0
    with path.open('rb') as f:
        while chunk := f.read(20 * 1024 * 1024):
            part = name.replace('/', '-') + '.part%03d' % len(parts)
            (dest / part).write_bytes(chunk)
            parts.append(part)
            digest.update(chunk)
            size += len(chunk)
    assert digest.hexdigest() == item['sha256'] and size == item['size']
    manifest[name] = dict(parts=parts, sha256=item['sha256'], size=size)
(dest / 'manifest.json').write_text(json.dumps(manifest, indent=2))
(dest / 'voices.json').write_text(json.dumps(catalog, indent=2))
