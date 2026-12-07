"""Package an explicit public file list; never include local device images or logs."""
from pathlib import Path
import argparse, hashlib, shutil, zipfile

ROOT=Path(__file__).resolve().parents[1]
VERSION='1.0.1'
parser=argparse.ArgumentParser();parser.add_argument('--arch',choices=['x64','x86']);args=parser.parse_args()
DIST=ROOT/'dist';DIST.mkdir(exist_ok=True)
docs=['USER_GUIDE_RU.txt','USER_GUIDE_EN.txt','LIMITATIONS.md','TEST_RESULTS.md','SBU_FORMAT.md']
base=['LICENSE','THIRD_PARTY_NOTICES.md','CHANGELOG.md']
architectures=[args.arch] if args.arch else ['x64','x86']
for arch in architectures:
    executable=ROOT/'build'/arch/'SoftBlogUSBImage.exe'
    if not executable.is_file():raise SystemExit('Build first: '+str(executable))
    folder=DIST/f'SoftBlogUSBImage-{VERSION}-{arch}-portable'
    folder.mkdir(exist_ok=True)
    shutil.copy2(executable,folder/'SoftBlogUSBImage.exe')
    for name in base:shutil.copy2(ROOT/name,folder/name)
    for name in docs:
        if name.endswith('.txt'):
            (folder/name).write_text((ROOT/'docs'/name).read_text(encoding='utf-8-sig'),encoding='utf-8-sig')
        else:shutil.copy2(ROOT/'docs'/name,folder/name)
    (folder/'locales').mkdir(exist_ok=True)
    for language in ['ru','en']:shutil.copy2(ROOT/'locales'/(language+'.ini'),folder/'locales'/(language+'.ini'))
    (folder/'licenses').mkdir(exist_ok=True)
    for name in ['zlib','zstd']:shutil.copy2(ROOT/'third_party'/name/'LICENSE',folder/'licenses'/(name+'.txt'))
    # ZIP entries come from a whitelist, not from an existing portable folder that might hold user settings.
    names=['SoftBlogUSBImage.exe',*base,*docs,'locales/ru.ini','locales/en.ini','licenses/zlib.txt','licenses/zstd.txt']
    archive=DIST/(folder.name+'.zip')
    with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as z:
        for name in names:z.write(folder/name,folder.name+'/'+name)
    print(archive.name,archive.stat().st_size)

source=DIST/f'SoftBlogUSBImage-{VERSION}-source.zip'
roots=['src','resources','locales','tests','docs','scripts','third_party','.github']
top=['README.md','README_RU.md','LICENSE','CHANGELOG.md','BUILD.md','CONTRIBUTING.md','SECURITY.md','THIRD_PARTY_NOTICES.md','.gitignore','.gitattributes','.clang-format']
files=[ROOT/name for name in top]
if (ROOT/'downloads'/'README.md').exists():files.append(ROOT/'downloads'/'README.md')
for root in roots:
    files.extend(p for p in (ROOT/root).rglob('*') if p.is_file() and '__pycache__' not in p.parts)
with zipfile.ZipFile(source,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as z:
    for p in sorted(files):z.write(p,'SoftBlogUSBImage/'+p.relative_to(ROOT).as_posix())
print(source.name,source.stat().st_size)
sums=[]
for p in sorted(DIST.glob('*.zip')):
    with p.open('rb') as f:digest=hashlib.file_digest(f,'sha256').hexdigest()
    sums.append(digest+'  '+p.name)
(DIST/'SHA256SUMS.txt').write_text('\n'.join(sums)+'\n',encoding='utf-8')
