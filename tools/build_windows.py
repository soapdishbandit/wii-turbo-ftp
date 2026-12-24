from pathlib import Path
import subprocess,concurrent.futures,shlex,re,json,hashlib,os,argparse
root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser(description="Build with project-local libogc2; never modify global SDK")
parser.add_argument("--devkitpro",type=Path,default=Path("C:/devkitPro"))
parser.add_argument("--sdk-dir",type=Path,default=root/"build/ogc2-sdk")
parser.add_argument("--out",type=Path,default=root/"build/local-cidr")
parser.add_argument("--dhcp-diag",action="store_true",help="Build isolated DHCP/ASIX diagnosis app")
args=parser.parse_args()
sdk=args.sdk_dir.resolve()
libogc=sdk/"libogc2"
inc=libogc/"wii/include"
lib=libogc/"wii/lib"
source_root=sdk/"ogc-src"
out=args.out.resolve()
out.mkdir(exist_ok=True,parents=True)
kit=args.devkitpro.resolve()/"devkitPPC/bin"
cc=kit/"powerpc-eabi-gcc.exe"; ar=kit/"powerpc-eabi-ar.exe"
rules=libogc/"wii_rules"
assert inc.is_dir() and lib.is_dir(),(inc,lib)
assert rules.is_file(), rules
rule_text=rules.read_text()
match=re.search(r"^MACHDEP\s*[:?+]?=\s*(.+)$",rule_text,re.M)
mach=shlex.split(match.group(1)) if match else []
assert all("$" not in x for x in mach),mach
print("Wii flags:",mach,flush=True)
cmds=[]
def run(args):
    args=[str(x) for x in args]
    cmds.append(args)
    r=subprocess.run(args,cwd=root,capture_output=True,text=True,errors="replace")
    if r.returncode:
        print("FAILED",shlex.join(args),r.stdout,r.stderr,flush=True)
        raise RuntimeError(r.returncode)
    if r.stderr:print(r.stderr,flush=True)
def compile_one(job):
    src,obj,flags=job
    obj.parent.mkdir(parents=True,exist_ok=True)
    run([cc,*flags,"-c",src,"-o",obj])
    print("Compiled",src.relative_to(root),flush=True)
    return obj
base=["-g","-O2","-Wall",*mach]+(["-DTURBO_DHCP_DIAG"] if args.dhcp_diag else [])
sources=[]
for rel in ["source","lwip/core","lwip/core/ipv4","lwip/api","lwip/netif"]:
    sources.extend(sorted((root/rel).glob("*.c")))
flags=[*base,"-D_REENTRANT",*[f"-I{root/d}" for d in ["include","source","source/port","lwip/include"]],f"-I{inc}"]
jobs=[(p,out/"obj"/p.relative_to(root).with_suffix(".o"),flags) for p in sources]
with concurrent.futures.ThreadPoolExecutor(6) as pool: objs=list(pool.map(compile_one,jobs))
archive=out/"libwiieth.a"
if archive.exists():archive.unlink()
run([ar,"-rcs",archive,*objs])
app=root/"examples/turboftp"
app_flags=[*base,f"-I{root/'include'}",f"-I{inc}"]
jobs=[(p,out/"app"/p.with_suffix(".o").name,app_flags) for p in sorted((app/"source").glob("*.c"))]
driver_flags=["-g","-O2","-DLIBOGC_INTERNAL","-DGEKKO","-DHW_RVL","-mcpu=750","-meabi","-msdata=sysv","-mhard-float","-Wa,-mbroadway","-ffunction-sections","-fdata-sections","-fno-strict-aliasing","-Wall","-Wno-address-of-packed-member","-Wno-prio-ctor-dtor",*[f"-I{x}" for x in [source_root,inc,inc/"ogc",inc/"ogc/machine"]]]
jobs.append((app/"driver/usbstorage_profile.c",out/"app/usbstorage_profile.o",driver_flags))
with concurrent.futures.ThreadPoolExecutor(4) as pool: objs=list(pool.map(compile_one,jobs))
elf=out/"wiieth-turboftp.elf"; dol=out/"wiieth-turboftp.dol"
run([cc,*objs,"-g",*mach,f"-Wl,-Map,{out/'wiieth-turboftp.map'}",f"-L{out}","-lwiieth",f"-L{lib}","-lfat","-lwiiuse","-lbte","-logc","-lm","-o",elf])
run([args.devkitpro.resolve()/"tools/bin/elf2dol.exe",elf,dol])
(out/"commands.json").write_text(json.dumps(cmds,indent=2))
print("DOL",dol.stat().st_size,hashlib.sha256(dol.read_bytes()).hexdigest(),flush=True)
