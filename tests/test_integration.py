"""Integration tests use only generated files. No physical device is opened or modified."""
from pathlib import Path
import argparse, hashlib, json, os, struct, subprocess, time, unittest, uuid, zlib, gzip

P=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser();parser.add_argument('--arch',default='x64');args,_=parser.parse_known_args()
EXE=P/'build'/args.arch/'SoftBlogUSBImage.exe'
WORK=P/'build'/('test-'+args.arch+'-'+time.strftime('%Y%m%d-%H%M%S'));WORK.mkdir(parents=True,exist_ok=True)
def run(*a,ok=True):
    r=subprocess.run([str(EXE),*map(str,a)],capture_output=True,timeout=180)
    out=r.stdout.decode('utf-8',errors='replace')+r.stderr.decode('utf-8',errors='replace')
    if ok and r.returncode: raise AssertionError(f'Command failed ({r.returncode}): {a}\n{out}')
    if not ok and not r.returncode: raise AssertionError(f'Unsafe input accepted: {a}\n{out}')
    return out
def p16(b,o,x):struct.pack_into('<H',b,o,x)
def p32(b,o,x):struct.pack_into('<I',b,o,x)
def p64(b,o,x):struct.pack_into('<Q',b,o,x)
def sha(p):return hashlib.file_digest(open(p,'rb'),'sha256').hexdigest()

def lfn(name,short):
    checksum=0
    for c in short:checksum=(((checksum&1)<<7)+(checksum>>1)+c)&255
    chars=list(struct.unpack('<'+'H'*(len(name.encode('utf-16le'))//2),name.encode('utf-16le')))+[0]
    chunks=[chars[i:i+13] for i in range(0,len(chars),13)]
    result=[]
    for i in range(len(chunks)-1,-1,-1):
        d=bytearray(32);d[0]=(i+1)|(0x40 if i==len(chunks)-1 else 0);d[11]=15;d[13]=checksum
        for at,ch in zip([1,3,5,7,9,14,16,18,20,22,24,28,30],chunks[i]+[65535]*13):p16(d,at,ch)
        result.append(d)
    return b''.join(result)

def fat_fixture(f32=False):
    sectors=131072 if f32 else 32768;reserved=32 if f32 else 1;fats=2;fatsecs=1024 if f32 else 128;rootentries=0 if f32 else 512
    data=(reserved+fats*fatsecs+(rootentries*32+511)//512)*512
    b=bytearray(b'\xa7'*(sectors*512));boot=bytearray(512);boot[:3]=b'\xeb\x58\x90' if f32 else b'\xeb\x3c\x90';boot[3:11]=b'MSDOS5.0';p16(boot,11,512);boot[13]=1;p16(boot,14,reserved);boot[16]=fats;p16(boot,17,rootentries)
    if sectors<=65535:p16(boot,19,sectors)
    else:p32(boot,32,sectors)
    boot[21]=0xf8;p16(boot,24,63);p16(boot,26,255);boot[510:]=b'\x55\xaa'
    if f32:
        p32(boot,36,fatsecs);p32(boot,44,2);p16(boot,48,1);p16(boot,50,6);boot[64]=128;boot[66]=41;p32(boot,67,0x76543210);boot[71:82]=b'SOFTBLOG   ';boot[82:90]=b'FAT32   ';b[512:reserved*512]=bytes((reserved-1)*512);b[6*512:7*512]=boot
    else:
        p16(boot,22,fatsecs);boot[36]=128;boot[38]=41;p32(boot,39,0x12345678);boot[43:54]=b'SOFTBLOG   ';boot[54:62]=b'FAT16   '
    b[:512]=boot
    table=bytearray(fatsecs*512)
    for i in range(4):
        if f32:p32(table,i*4,0x0ffffff8 if i==0 else 0x0fffffff)
        else:p16(table,i*2,0xfff8 if i==0 else 0xffff)
    for i in range(fats):b[(reserved+i*fatsecs)*512:(reserved+(i+1)*fatsecs)*512]=table
    root=data if f32 else (reserved+fats*fatsecs)*512;rootlen=512 if f32 else rootentries*32;b[root:root+rootlen]=bytes(rootlen)
    name='Проверка ёжика.txt';short=b'TEST    TXT';content='Файл с буквой ё. SoftBlog USB Image.\n'.encode('utf-8');records=lfn(name,short);entry=bytearray(32);entry[:11]=short;entry[11]=32;cluster=3 if f32 else 2;p16(entry,26,cluster);p32(entry,28,len(content));records+=entry;b[root:root+len(records)]=records;b[data+(cluster-2)*512:data+(cluster-2)*512+len(content)]=content
    return bytes(b),{'data':data,'cluster':cluster,'name':name,'content':content,'clusters':(sectors*512-data)//512,'used':2}

def exfat_fixture():
    sectors=65536;heap=128;count=(sectors-heap)//8;cluster=4096
    b=bytearray(b'\xb6'*(sectors*512));boot=bytearray(512);boot[:3]=b'\xeb\x76\x90';boot[3:11]=b'EXFAT   ';p64(boot,72,sectors);p32(boot,80,24);p32(boot,84,64);p32(boot,88,heap);p32(boot,92,count);p32(boot,96,2);p16(boot,104,0x100);boot[108:111]=bytes([9,3,1]);boot[510:]=b'\x55\xaa';b[:512]=boot
    table=bytearray(64*512)
    for c in [0,1,2,3,4]:p32(table,c*4,0xffffffff)
    b[24*512:88*512]=table;root=heap*512;b[root:root+cluster]=bytes(cluster);b[root]=0x81;p32(b,root+20,3);p64(b,root+24,(count+7)//8)
    bitmap=bytearray(cluster);bitmap[0]=7;b[root+cluster:root+cluster*2]=bitmap
    b[512:12*512]=bytes(11*512);checksum=0
    for i,value in enumerate(b[:11*512]):
        if i not in (106,107,112):checksum=(((checksum&1)<<31)+(checksum>>1)+value)&0xffffffff
    for at in range(11*512,12*512,4):p32(b,at,checksum)
    b[12*512:24*512]=b[:12*512]
    return bytes(b),{'data':root,'cluster':cluster,'count':count}

def ntfs_fixture(dirty=False):
    size=32*1024*1024;cluster=4096;b=bytearray(b'\xd4'*size);boot=bytearray(512);boot[:3]=b'\xeb\x52\x90';boot[3:11]=b'NTFS    ';p16(boot,11,512);boot[13]=8;p64(boot,40,size//512-1);p64(boot,48,4);p64(boot,56,8);boot[64]=246;boot[68]=1;boot[510:]=b'\x55\xaa';b[:512]=boot;b[-512:]=boot
    def record(attr):
        rec=bytearray(1024);rec[:4]=b'FILE';p16(rec,4,48);p16(rec,6,3);p16(rec,20,56);p16(rec,22,1);p32(rec,24,56+len(attr)+8);p32(rec,28,1024);rec[56:56+len(attr)]=attr;p32(rec,56+len(attr),0xffffffff);p16(rec,48,0xa55a)
        for i in [1,2]:p16(rec,48+i*2,struct.unpack_from('<H',rec,i*512-2)[0]);p16(rec,i*512-2,0xa55a)
        return rec
    def data_attr(lcn,length,size):
        a=bytearray(72);p32(a,0,0x80);p32(a,4,72);a[8]=1;p64(a,24,length-1);p16(a,32,64);p64(a,40,length*cluster);p64(a,48,size);p64(a,56,size);a[64:68]=bytes([0x11,length,lcn,0]);return a
    b[4*cluster:8*cluster]=bytes(4*cluster);b[4*cluster:4*cluster+1024]=record(data_attr(4,4,4*cluster))
    b[4*cluster+6*1024:4*cluster+7*1024]=record(data_attr(10,1,1024))
    volume=bytearray(40);p32(volume,0,0x70);p32(volume,4,40);p32(volume,16,12);p16(volume,20,24);volume[32:34]=bytes([3,1]);p16(volume,34,1 if dirty else 0)
    b[4*cluster+3*1024:4*cluster+4*1024]=record(volume)
    bits=bytearray(4096)
    for cl in [0,4,5,6,7,10,20]:bits[cl//8]|=1<<(cl%8)
    b[10*cluster:11*cluster]=bits
    return bytes(b),[0,4,5,6,7,10,20]

def gpt_fixture(sector=512):
    n=32*1024*1024//sector;b=bytearray(n*sector);b[510:512]=b'\x55\xaa';b[446+4]=0xee;p32(b,454,1);p32(b,458,n-1)
    table=bytearray(128*128);partType=uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le
    for i,(start,length) in enumerate([(1024*1024,16*1024*1024),(20*1024*1024,4*1024*1024)]):
        at=i*128;table[at:at+16]=partType;table[at+16:at+32]=uuid.UUID(int=i+1).bytes_le;p64(table,at+32,start//sector);p64(table,at+40,(start+length)//sector-1);name=('Раздел '+str(i+1)).encode('utf-16le');table[at+56:at+56+len(name)]=name
    count=(len(table)+sector-1)//sector;diskGuid=uuid.UUID('12345678-1234-5678-9876-123456789abc').bytes_le
    def header(lba,other,tableAt):
        h=bytearray(sector);h[:8]=b'EFI PART';p32(h,8,0x10000);p32(h,12,92);p64(h,24,lba);p64(h,32,other);p64(h,40,2+count);p64(h,48,n-count-2);h[56:72]=diskGuid;p64(h,72,tableAt);p32(h,80,128);p32(h,84,128);p32(h,88,zlib.crc32(table));p32(h,16,zlib.crc32(h[:92]));return h
    b[sector:sector*2]=header(1,n-1,2);b[sector*2:sector*2+len(table)]=table;b[(n-count-1)*sector:(n-count-1)*sector+len(table)]=table;b[(n-1)*sector:n*sector]=header(n-1,1,n-count-1)
    data,_=fat_fixture();b[1024*1024:17*1024*1024]=data;b[20*1024*1024:24*1024*1024]=b'\x37'*(4*1024*1024)
    return bytes(b)

class Integration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fat,cls.fm=fat_fixture();cls.raw=WORK/'fat16.img';cls.raw.write_bytes(cls.fat)
        cls.fat32,cls.f32m=fat_fixture(True);cls.raw32=WORK/'fat32.img';cls.raw32.write_bytes(cls.fat32)
    def test_01_raw_exact_roundtrip(self):
        for extension in ['img','ima','raw','bin']:
            path=WORK/('exact.'+extension);run('--backup-file',self.raw,path);self.assertEqual(path.read_bytes(),self.fat)
            restored=WORK/(extension+'-restored.img');run('--restore-file',path,restored);self.assertEqual(restored.read_bytes(),self.fat);self.assertIn('matches',run('--verify',path))
    def test_02_compressed_roundtrip(self):
        for suffix in ['img.gz','img.zst','sbu']:
            p=WORK/('compressed.'+suffix);run('--backup-file',self.raw,p);rest=WORK/(suffix+'.restored');run('--restore-file',p,rest);self.assertEqual(rest.read_bytes(),self.fat);run('--verify',p);self.assertLess(p.stat().st_size,len(self.fat)//4)
            if suffix=='img.gz':self.assertEqual(gzip.decompress(p.read_bytes()),self.fat)
    def test_03_compact_fat16(self):
        p=WORK/'fat16-compact.sbu';run('--backup-file',self.raw,p,'--compact');rest=WORK/'fat16-compact-restored.img';run('--restore-file',p,rest);data=rest.read_bytes();self.assertEqual(data[:self.fm['data']],self.fat[:self.fm['data']]);self.assertEqual(data[self.fm['data']:self.fm['data']+1024],self.fat[self.fm['data']:self.fm['data']+1024]);self.assertEqual(data[self.fm['data']+1024:],bytes(len(data)-self.fm['data']-1024));self.assertLess(p.stat().st_size,128*1024)
    def test_04_compact_fat32(self):
        p=WORK/'fat32-compact.sbu';run('--backup-file',self.raw32,p,'--compact');rest=WORK/'fat32-compact-restored.img';run('--restore-file',p,rest);data=rest.read_bytes();end=self.f32m['data']+1024;self.assertEqual(data[:end],self.fat32[:end]);self.assertEqual(data[end:],bytes(len(data)-end))
    def test_05_exfat_allocation(self):
        b,m=exfat_fixture();raw=WORK/'exfat.img';raw.write_bytes(b);p=WORK/'exfat.sbu';run('--backup-file',raw,p,'--compact');rest=WORK/'exfat-restored.img';run('--restore-file',p,rest);data=rest.read_bytes();end=m['data']+3*m['cluster'];self.assertEqual(data[:end],b[:end]);self.assertEqual(data[end:],bytes(len(data)-end));self.assertIn('allocation bitmap used',(WORK/'exfat.sbu.layout.txt').read_text(encoding='utf-8'))
    def test_06_unknown_partition_full_fallback(self):
        b=bytearray(2*1024*1024);b[65536:]=os.urandom(len(b)-65536);raw=WORK/'unknown.img';raw.write_bytes(b);p=WORK/'unknown.sbu';run('--backup-file',raw,p,'--compact');rest=WORK/'unknown-restored.img';run('--restore-file',p,rest);self.assertEqual(rest.read_bytes(),b)
    def test_07_gpt_relocation(self):
        for sector in [512,4096]:
            raw=WORK/f'gpt-{sector}.img';raw.write_bytes(gpt_fixture(sector));self.assertIn('GPT',run('--info',raw));rest=WORK/f'gpt-larger-{sector}.img';run('--restore-file',raw,rest,'--capacity',40*1024*1024);self.assertIn('GPT',run('--info',rest));data=rest.read_bytes();self.assertEqual(data[-sector:-sector+8],b'EFI PART');self.assertEqual(data[1024*1024:17*1024*1024],raw.read_bytes()[1024*1024:17*1024*1024])
    def test_08_gpt_corruption(self):
        b=bytearray(gpt_fixture());b[512+24]^=1;p=WORK/'bad-gpt.img';p.write_bytes(b);run('--info',p,ok=False)
    def test_09_hash_algorithms(self):
        for algorithm,name in [('SHA256','sha256'),('SHA512','sha512'),('SHA1','sha1'),('MD5','md5')]:self.assertEqual(run('--hash',self.raw,'--algorithm',algorithm).strip(),hashlib.new(name,self.fat).hexdigest())
    def test_10_truncated_and_damaged_images(self):
        for suffix in ['sbu','img.gz','img.zst']:
            original=WORK/('compressed.'+suffix)
            if not original.exists():run('--backup-file',self.raw,original)
            b=original.read_bytes();p=WORK/('truncated.'+suffix);p.write_bytes(b[:-10]);run('--verify',p,ok=False)
            p=WORK/('damaged.'+suffix);d=bytearray(b);d[len(d)//2]^=127;p.write_bytes(d);run('--verify',p,ok=False)
    def test_11_checksum_mismatch(self):
        p=WORK/'wronghash.img';p.write_bytes(self.fat);Path(str(p)+'.sha256').write_text('0'*64+'  wronghash.img\n');run('--verify',p,ok=False)
    def test_12_too_small_and_overwrite_refused(self):
        run('--restore-file',self.raw,WORK/'too-small.img','--capacity',1024,ok=False)
        run('--backup-file',self.raw,self.raw,ok=False);self.assertEqual(self.raw.read_bytes(),self.fat)
        run('--restore-file',self.raw,self.raw,ok=False)
    def test_13_device_namespace_refused(self):
        for path in [r'\\.\PhysicalDrive0',r'\\.\C:',r'\\?\GLOBALROOT\Device\Harddisk0\Partition0']:
            run('--restore-file',self.raw,path,ok=False);run('--backup-file',path,WORK/'forbidden.img',ok=False)
    def test_14_file_browsing_and_extraction(self):
        for raw,m in [(self.raw,self.fm),(self.raw32,self.f32m)]:
            self.assertIn(m['name'],run('--list-files',raw));dest=WORK/(raw.stem+'-extracted.txt');run('--extract-file',raw,dest,'--entry',m['name']);self.assertEqual(dest.read_bytes(),m['content'])
    def test_15_iso_cyrillic_files(self):
        folder=WORK/'iso-input';folder.mkdir();(folder/'Проверка ёжика.txt').write_text('Кириллица и ё\n',encoding='utf-8');(folder/'Long folder name').mkdir();(folder/'Long folder name'/'test.txt').write_text('nested')
        iso=WORK/'russian.iso';run('--iso',folder,iso,'--systems',3);self.assertIn('ISO',run('--info',iso));self.assertIn('Проверка ёжика.txt',run('--list-files',iso));dest=WORK/'iso-extracted.txt';run('--extract-file',iso,dest,'--entry','Проверка ёжика.txt');self.assertEqual(dest.read_text(encoding='utf-8'),'Кириллица и ё\n');run('--verify',iso)
    def test_16_iso_udf(self):
        folder=WORK/'udf-input';folder.mkdir();(folder/'file.txt').write_text('udf');iso=WORK/'udf.iso';run('--iso',folder,iso,'--systems',4);data=iso.read_bytes();self.assertIn(b'NSR0',data[:128*1024]);run('--verify',iso)
    def test_17_compare_mismatch_offset(self):
        run('--compare-file',self.raw,self.raw);b=bytearray(self.fat);b[7777]^=1;p=WORK/'mismatch.img';p.write_bytes(b);self.assertIn('7777',run('--compare-file',self.raw,p,ok=False))
    def test_18_dirty_or_different_fat_fallback(self):
        b=bytearray(self.fat);b[512+2*2]^=1;p=WORK/'mismatched-fat.img';p.write_bytes(b);out=WORK/'fallback.sbu';run('--backup-file',p,out,'--compact');self.assertIn('FULL COPY',Path(str(out)+'.layout.txt').read_text(encoding='utf-8'));rest=WORK/'fallback-restored.img';run('--restore-file',out,rest);self.assertEqual(rest.read_bytes(),b)
    def test_19_rejected_future_sbu(self):
        p=WORK/'future.sbu';h=bytearray(256);h[:8]=b'SBUIMG1\0';p32(h,8,999);p.write_bytes(h);run('--info',p,ok=False)
    def test_20_locales_complete(self):
        def keys(p):return {line.split('=',1)[0] for line in p.read_text(encoding='utf-8').splitlines() if '=' in line}
        self.assertEqual(keys(P/'locales/en.ini'),keys(P/'locales/ru.ini'))
    def test_21_ntfs_allocation(self):
        b,used=ntfs_fixture();raw=WORK/'ntfs.img';raw.write_bytes(b);out=WORK/'ntfs-compact.sbu';run('--backup-file',raw,out,'--compact');self.assertIn('allocation bitmap used',Path(str(out)+'.layout.txt').read_text(encoding='utf-8'));rest=WORK/'ntfs-restored.img';run('--restore-file',out,rest);data=rest.read_bytes()
        for cl in used:self.assertEqual(data[cl*4096:(cl+1)*4096],b[cl*4096:(cl+1)*4096])
        self.assertEqual(data[4096:4*4096],bytes(3*4096));self.assertEqual(data[-512:],b[-512:])
    def test_22_invalid_sbu_ranges(self):
        original=WORK/'fat16-compact.sbu'
        if not original.exists():run('--backup-file',self.raw,original,'--compact')
        b=bytearray(original.read_bytes());at=struct.unpack_from('<Q',b,48)[0];p64(b,at,2**64-512);length=struct.unpack_from('<Q',b,56)[0];b[80:112]=hashlib.sha256(b[at:at+length]).digest();p32(b,252,zlib.crc32(b[:252]));p=WORK/'bad-ranges.sbu';p.write_bytes(b);run('--info',p,ok=False)
    def test_23_dirty_ntfs_full_fallback(self):
        b,_=ntfs_fixture(True);raw=WORK/'dirty-ntfs.img';raw.write_bytes(b);out=WORK/'dirty-ntfs.sbu';run('--backup-file',raw,out,'--compact');self.assertIn('FULL COPY',Path(str(out)+'.layout.txt').read_text(encoding='utf-8'));rest=WORK/'dirty-ntfs-restored.img';run('--restore-file',out,rest);self.assertEqual(rest.read_bytes(),b)
    def test_24_dirty_fat_full_fallback(self):
        b=bytearray(self.fat);p16(b,512+2,0x7fff);p16(b,(1+128)*512+2,0x7fff);raw=WORK/'dirty-fat.img';raw.write_bytes(b);out=WORK/'dirty-fat.sbu';run('--backup-file',raw,out,'--compact');self.assertIn('FULL COPY',Path(str(out)+'.layout.txt').read_text(encoding='utf-8'));rest=WORK/'dirty-fat-restored.img';run('--restore-file',out,rest);self.assertEqual(rest.read_bytes(),b)

if __name__=='__main__':
    suite=unittest.defaultTestLoader.loadTestsFromTestCase(Integration)
    started=time.time();result=unittest.TextTestRunner(verbosity=2).run(suite)
    report={'architecture':args.arch,'tests':result.testsRun,'failures':[(str(t),v) for t,v in result.failures],'errors':[(str(t),v) for t,v in result.errors],'seconds':round(time.time()-started,2),'work':str(WORK),'physical_device_writes':False}
    (P/'build'/f'test-results-{args.arch}.json').write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding='utf-8')
    raise SystemExit(not result.wasSuccessful())
