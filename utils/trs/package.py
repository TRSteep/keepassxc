"""Build a clean Windows x64 archive from an MSYS2 UCRT64 build and verify it."""
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
BUILD, PREFIX, OUT = [Path(p).resolve() for p in sys.argv[1:]]
OUT.mkdir(exist_ok=True, parents=True)
version = re.search(r'#define KEEPASSXC_VERSION "([^"]+)"',
                    (BUILD / "src/config-keepassx.h").read_text()).group(1)
if not re.fullmatch(r"2\.8\.0-TRS\.\d+", version):
    raise SystemExit("Unexpected TRS version: " + version)
name = f"KeePassXC-{version}-x64-Portable"
tools = Path(shutil.which("objdump.exe")).parent
system = Path(os.environ["SystemRoot"]) / "System32"
plugins = PREFIX / "share/qt6/plugins"


def put(source, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, dest)


def dependencies(root):
    pending = list(root.rglob("*.exe")) + list(root.rglob("*.dll"))
    seen = set()
    while pending:
        file = pending.pop()
        if file in seen:
            continue
        seen.add(file)
        data = subprocess.check_output([tools / "objdump.exe", "-p", file]).decode(errors="replace")
        for dll in re.findall(r"DLL Name:\s*([^\r\n]+)", data):
            dll = dll.strip()
            if dll.lower().startswith(("api-ms-", "ext-ms-")) or (root / dll).exists():
                continue
            src = next((d / dll for d in (PREFIX / "bin", tools) if (d / dll).is_file()), None)
            if src:
                put(src, root / dll)
                pending.append(root / dll)
            elif not (system / dll).exists():
                raise SystemExit(f"{file.name} requires missing {dll}")


def stage(root):
    for rel in ("KeePassXC.exe", "cli/keepassxc-cli.exe", "proxy/keepassxc-proxy.exe"):
        put(BUILD / "src" / rel, root / Path(rel).name)
    (root / ".portable").touch()
    (root / "config").mkdir()
    (root / "config/keepassxc.ini").write_text("[GUI]\nLanguage=ru\n", encoding="ascii")
    (root / "qt.conf").write_text("[Paths]\nPlugins=.\nTranslations=share/translations\n", encoding="ascii")
    put(ROOT / "utils/trs/README-RU.txt", root / "README-RU.txt")
    for qm in (BUILD / "share/translations").glob("keepassxc_*.qm"):
        put(qm, root / "share/translations" / qm.name)
    for qm in ("qtbase_ru.qm", "qt_ru.qm"):
        put(PREFIX / "share/qt6/translations" / qm, root / "share/translations" / qm)
    for wordlist in (ROOT / "share/wordlists").glob("*.wordlist"):
        put(wordlist, root / "share/wordlists" / wordlist.name)
    icon = "share/icons/application/256x256/apps/keepassxc.png"
    put(ROOT / icon, root / icon)
    for sub in ("platforms/qwindows.dll", "networkinformation/qnetworklistmanager.dll",
                "tls/qschannelbackend.dll", "tls/qopensslbackend.dll", "iconengines/qsvgicon.dll"):
        put(plugins / sub, root / sub)
    for sub in ("styles", "imageformats"):
        for file in (plugins / sub).glob("*.dll"):
            put(file, root / sub / file.name)
    # MSYS2 names these DLLs after the packaged OpenSSL ABI (3, 4, ...).
    # Keep each SSL library with its matching crypto library, without renaming.
    pairs = []
    for ssl in (PREFIX / "bin").glob("libssl*.dll"):
        crypto = ssl.with_name(ssl.name.replace("libssl", "libcrypto", 1))
        if crypto.is_file():
            pairs.append((ssl, crypto))
    if not pairs:
        raise SystemExit("Cannot find a matching MSYS2 OpenSSL runtime pair")
    for pair in pairs:
        for dll in pair:
            print("Including", dll.name)
            put(dll, root / dll.name)
    dependencies(root)
    for f in [ROOT / "COPYING", *ROOT.glob("LICENSE.*")]:
        put(f, root / "licenses" / f.name)
    for base in {PREFIX, tools.parent}:
        for pkg in ("qt6-base qt6-svg qt6-translations gcc libgcc libwinpthread libbotan openssl "
                    "icu zstd zlib xz sqlite3 minizip qrencode libjpeg-turbo libpng freetype harfbuzz "
                    "graphite2 libb2 pcre2 double-conversion brotli bzip2 libiconv libffi glib2 md4c "
                    "gettext-runtime").split():
            folder = base / "share/licenses" / pkg
            if folder.is_dir():
                shutil.copytree(folder, root / "licenses" / pkg, dirs_exist_ok=True)
    for pattern in ("share/doc/botan-*/license.txt", "share/icu/*/LICENSE"):
        for f in PREFIX.glob(pattern):
            put(f, root / "licenses" / f.parent.name / f.name)


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    root = work / name
    stage(root)
    archive = work / (name + ".zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as out:
        for file in sorted(root.rglob("*")):
            if file.is_file():
                out.write(file, file.relative_to(work))
    with zipfile.ZipFile(archive) as z:
        z.extractall(work / "check")
    check = work / "check" / name
    if not (check / ".portable").is_file():
        raise SystemExit("Missing portable marker")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("QT_", "KPXC_"))}
    env.update(PATH=str(system), TEMP=tmp, TMP=tmp, QT_QPA_PLATFORM="windows", KPXC_VERIFY_PACKAGE="1")
    def run(command, *args):
        proc = subprocess.run([check / command, *args], cwd=check, env=env, timeout=90,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if proc.returncode:
            print(proc.stdout.decode(errors="replace"))
            proc.check_returncode()
        return proc.stdout
    info = run("KeePassXC.exe", "--debug-info")
    print(info.decode(errors="replace"))
    if version.encode() not in info or version.encode() not in run("keepassxc-cli.exe", "--version"):
        raise SystemExit("Version mismatch")
    put(BUILD / "tests/gui/testlinkedentries.exe", check / "testlinkedentries.exe")
    put(PREFIX / "bin/Qt6Test.dll", check / "Qt6Test.dll")
    report = OUT / "linked-entries.txt"
    try:
        run("testlinkedentries.exe", "-o", str(report) + ",txt", "-v2")
    finally:
        if report.exists():
            print(report.read_text(encoding="utf-8", errors="replace")[-1700:])
    sha = hashlib.sha256(archive.read_bytes()).hexdigest()
    (OUT / "SHA256.txt").write_text(f"{sha}  {archive.name}\n", encoding="ascii")
    shutil.copyfile(archive, OUT / archive.name)
    print(sha, archive.name)
