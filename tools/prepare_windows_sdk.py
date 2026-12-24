from pathlib import Path
import requests,hashlib,concurrent.futures,tarfile,shutil,time,argparse
parser=argparse.ArgumentParser(description="Prepare pinned libogc2 in an isolated directory")
parser.add_argument("--sdk-dir",type=Path,default=Path(__file__).resolve().parents[1]/"build/ogc2-sdk")
root=parser.parse_args().sdk_dir.resolve()
root.mkdir(parents=True,exist_ok=True)
digest="f5701b40897c85eef665f09b2ab14df8178fbec3a66b4b20d7597863230e2f38"
url="https://ghcr.io/v2/extremscorner/libogc2/blobs/sha256:"+digest
auth={}
size=105360283
step=4*1024*1024
def get(i):
    start=i*step; end=min(start+step,size)-1
    p=root/f"range-{i:03d}.bin"
    if p.exists() and p.stat().st_size==end-start+1:return p
    for attempt in range(4):
        try:
            with requests.get(url,headers={**auth,"Range":f"bytes={start}-{end}","Accept-Encoding":"identity"},timeout=(25,40),stream=True) as r:
                if r.status_code!=206 or r.headers.get("Content-Range")!=f"bytes {start}-{end}/{size}":raise ValueError((r.status_code,r.headers.get("Content-Range")))
                b=r.content
                if len(b)!=end-start+1:raise ValueError(len(b))
                p.write_bytes(b)
                print("Chunk",i,len(b),flush=True);return p
        except Exception as e:print("Retry",i,attempt+1,str(e)[:200],flush=True);time.sleep(1)
    raise RuntimeError(f"range {i} failed")
path=root/"libogc2-layer.tar.gz"
if not path.exists():
    token=requests.get("https://ghcr.io/token?scope=repository:extremscorner/libogc2:pull",timeout=20).json()["token"]
    auth={"Authorization":"Bearer "+token}
    with concurrent.futures.ThreadPoolExecutor(8) as pool: files=list(pool.map(get,range((size+step-1)//step)))
    with path.open("wb") as f:
        for p in files:
            with p.open("rb") as g:shutil.copyfileobj(g,f)
with path.open("rb") as f:assert hashlib.file_digest(f,"sha256").hexdigest()==digest
print("Pinned layer SHA-256 verified",flush=True)
with tarfile.open(path,"r:gz") as t:
    for m in t:
        n=m.name.lstrip("./")
        if not n.startswith("opt/devkitpro/libogc2/") or not m.isfile():continue
        rel=Path(n).relative_to("opt/devkitpro")
        if ".." in rel.parts:raise ValueError(n)
        p=root/rel;p.parent.mkdir(parents=True,exist_ok=True)
        with t.extractfile(m) as f,p.open("wb") as g:shutil.copyfileobj(f,g)
print("SDK extracted",len(list((root/"libogc2").rglob("*"))),flush=True)

# Pinned source snapshot required by the customized USB storage driver.
source_commit="f7926cef2432e623d18b03828007253d170ecc95"
source_path=root/"ogc-src.tar.gz"
if not source_path.exists():
    with requests.get("https://codeload.github.com/extremscorner/libogc2/tar.gz/"+source_commit,timeout=(30,90),stream=True) as r:
        r.raise_for_status()
        with source_path.with_suffix(".part").open("wb") as f:
            for chunk in r.iter_content(1024*1024):f.write(chunk)
        source_path.with_suffix(".part").replace(source_path)
with source_path.open("rb") as f:
    assert hashlib.file_digest(f,"sha256").hexdigest()=="2808c07a882304f8c6bb10674193d9d5be0de5f35e22a2896c71832b89c9d2cd"
with tarfile.open(source_path,"r:gz") as t:
    for m in t:
        if not m.isfile():continue
        rel=Path(m.name).parts[1:]
        if ".." in rel:raise ValueError(m.name)
        p=root.joinpath("ogc-src",*rel);p.parent.mkdir(parents=True,exist_ok=True)
        with t.extractfile(m) as f,p.open("wb") as g:shutil.copyfileobj(f,g)
print("Pinned source ready",source_commit)
