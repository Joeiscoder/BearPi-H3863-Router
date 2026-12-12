"""Apply once, to a fresh SDK checkout only."""
import secrets,shutil,subprocess,sys
from pathlib import Path
root=Path(__file__).resolve().parent
sdk=Path(sys.argv[1]).resolve()
src=sdk/'src'
if not (src/'build.py').is_file():sys.exit('Expected fbb_ws63 root with src/build.py')
if (sdk/'.git').exists():
    def git(*args):return subprocess.check_output(['git',*args],cwd=sdk).strip()
    if git('rev-parse','HEAD')!=b'aef5aca168ea0c067729dc66277c740827dd04c9' or git('status','--porcelain','--','src'):
        sys.exit('Use a clean checkout at the revision in README.md')
secret=src/'application/samples/wifi_test/softap_sample/local_wifi.h'
overlay=root/'overlay'
files=[(p,src/p.relative_to(overlay)) for p in overlay.rglob('*') if p.is_file()]
if secret.exists() or any(dst.exists() for _,dst in files):sys.exit('Destination already configured')
cmd=['git','apply','--ignore-space-change','--whitespace=nowarn']
for args in [['--check'],[]]:
    subprocess.run(cmd+args+[str(root/'router.patch')],cwd=sdk,check=True)
for p,dst in files:
    dst.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(p,dst)
with secret.open('x',encoding='ascii') as f:
    f.write('#define BP_SETUP_PASSWORD "'+secrets.token_hex(12)+'"\n')
with (sdk/'.gitignore').open('a',encoding='utf8') as f:
    f.write('\nlocal_wifi.h\n*.fwpkg\n/src/output/\n')
subprocess.run([sys.executable,str(root/'panel-v2/embed.py'),str(src)],check=True)
print('Private setup password file (do not publish):',secret)
