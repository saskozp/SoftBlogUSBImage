"""Fetch pinned upstream C sources. Only needed when rebuilding from a trimmed checkout."""
from pathlib import Path
import io, tarfile, urllib.request, hashlib
ROOT = Path(__file__).resolve().parents[1]
DEPS = [('zlib','1.3.2','https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v1.3.2'),
        ('zstd','1.5.7','https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7')]
for name,version,url in DEPS:
    dest=ROOT/'third_party'/name
    if (dest/'LICENSE').exists():
        print(name, 'already present'); continue
    data=urllib.request.urlopen(url,timeout=60).read()
    print(name,version,'archive sha256',hashlib.sha256(data).hexdigest(),flush=True)
    with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as archive:
        for item in archive.getmembers():
            parts=Path(item.name).parts[1:]
            if not parts or not item.isfile(): continue
            rel=Path(*parts)
            if '..' in rel.parts: raise ValueError('Unsafe archive')
            if name=='zlib' and not (len(parts)==1 and (rel.suffix in ('.c','.h') or rel.name in ('LICENSE','README','ChangeLog'))): continue
            if name=='zstd' and not (parts[0]=='lib' or rel.name in ('LICENSE','COPYING','README.md')): continue
            target=dest/rel; target.parent.mkdir(parents=True,exist_ok=True)
            target.write_bytes(archive.extractfile(item).read())
    (dest/'UPSTREAM.txt').write_text(url+'\nSHA256 '+hashlib.sha256(data).hexdigest()+'\n',encoding='utf-8')
