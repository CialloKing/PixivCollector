"""Build a private Windows candidate from a clean Release tree. Requires Python 3.11+."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
APP_DLL = "PixivCollectorRuntime.dll"
LAUNCHERS = {"PixivCollector.exe": b"runDesktop", "PixivCollectorCLI.exe": b"runCli"}
RUNTIME = [*LAUNCHERS, APP_DLL] + """
WebView2Loader.dll
Qt6Core.dll Qt6Gui.dll Qt6Widgets.dll Qt6Svg.dll Qt6Network.dll Qt6Concurrent.dll
archive.dll sqlite3.dll brotlicommon.dll brotlidec.dll bz2.dll double-conversion.dll
freetype.dll harfbuzz.dll jpeg62.dll libpng16.dll libsharpyuv.dll libwebp.dll
libwebpdemux.dll libwebpmux.dll libz.dll md4c.dll pcre2-16.dll
platforms/qwindows.dll tls/qschannelbackend.dll
imageformats/qgif.dll imageformats/qjpeg.dll imageformats/qwebp.dll
""".split()
PORTS = """
brotli bzip2 double-conversion freetype harfbuzz libarchive libjpeg-turbo libpng libwebp
md4c pcre2 qtbase qtimageformats qtsvg sqlite3 webview2-sdk wil zlib
""".split()


def copy_runtime(source, target):
    data = source.read_bytes()
    pe = struct.unpack_from("<I", data, 60)[0]
    if data[pe:pe + 6] != b"PE\0\0\x64\x86":
        raise ValueError(f"不是 x64 文件 {source.name}")
    # vcpkg 缓存可能来自另一台机器。只缩短未签名副本中的调试文件名和 Qt 诊断源文件名。
    signed = struct.unpack_from("<I", data, pe + 24 + 112 + 4 * 8)[0]
    if not signed and target.suffix == ".dll" and target.name != APP_DLL:
        def shorten(match):
            return re.split(rb"[\\/]", match[0])[-1].ljust(len(match[0]), b"\0")

        data = re.sub(rb"[A-Za-z]:[\\/][ -~]{1,500}\.(?:pdb|cpp)(?=\0)", shorten, data)
    lower = data.lower()
    for path in (str(ROOT), str(Path.home()), ":\\users\\", ":/users/"):
        for encoding in ("utf-8", "utf-16le"):
            if path.lower().encode(encoding) in lower:
                raise ValueError(f"仍有本机路径 {source.name}")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)


def stage(folder, build, ffmpeg):
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    values = dict(re.findall(r"^(\w+):\w+=(.*)$", cache, re.M))
    manifest = json.loads((ROOT / "vcpkg.json").read_text(encoding="utf-8"))
    version = manifest["version-semver"]
    if values["CMAKE_PROJECT_VERSION"] != version or values["CMAKE_PROJECT_NAME"] != "PixivCollector":
        raise ValueError("请重新配置匹配版本的独立构建目录")
    linker = Path(values["CMAKE_LINKER"])
    tools = linker.parents[3]
    crt = tools.parents[2] / "Redist/MSVC" / tools.name / "x64"
    runtime, = crt.glob("Microsoft.VC*.CRT")
    for name in RUNTIME:
        copy_runtime(build / "Release" / name, folder / name)
    for name in "msvcp140 msvcp140_1 msvcp140_2 vcruntime140 vcruntime140_1".split():
        copy_runtime(runtime / (name + ".dll"), folder / (name + ".dll"))
    copy_runtime(ffmpeg, folder / "ffmpeg.exe")
    for lib in "avcodec avdevice avfilter avformat avutil swresample swscale".split():
        dll, = ffmpeg.parent.glob(lib + "-[0-9]*.dll")
        copy_runtime(dll, folder / dll.name)

    # 在干净的搜索路径中验证媒体工具及其编码器，并检查延迟之外的直接依赖。
    env = dict(os.environ, PATH=str(Path(os.environ["SystemRoot"]) / "System32"))
    def media(*args):
        return subprocess.check_output([folder / "ffmpeg.exe", "-hide_banner", *args],
                                       cwd=folder, env=env, text=True, encoding="utf-8")

    ffversion = media("-version")
    encoders = media("-encoders")
    for codec in ("libx264", "libvpx-vp9", "gif", "apng"):
        if codec not in encoders:
            raise ValueError("缺少编码器 " + codec)
    files = [p for p in folder.rglob("*") if p.is_file()]
    # 增量构建可能留下旧版 EXE，单看目录中存在运行库无法确认两个入口都已切换。
    dumpbin = linker.with_name("dumpbin.exe")
    for name, entry in LAUNCHERS.items():
        symbols = subprocess.check_output([dumpbin, "/imports:" + APP_DLL, folder / name])
        if entry not in symbols.split():
            raise ValueError(f"{name} 未从 {APP_DLL} 导入 {entry.decode()}")
    imports = subprocess.check_output([dumpbin, "/dependents", *files])
    for name in re.findall(rb"(?im)^    ([\w.-]+\.dll)\s*$", imports):
        dll = name.decode().lower()
        if not (dll.startswith("api-ms-") or (folder / dll).is_file() or (Path(env["PATH"]) / dll).is_file()):
            raise ValueError("缺少依赖 " + dll)

    licenses = folder / "licenses"
    licenses.mkdir()
    shutil.copyfile(ffmpeg.parent.parent / "LICENSE", licenses / "FFmpeg.txt")
    lines = [f"PixivCollector v{version} · Release x64 · MSVC {tools.name} CRT",
             "VC 运行库来自 Visual Studio 的 Redist。系统提供 WIC 和 Schannel。WebView2 Runtime 另装。",
             "vcpkg " + manifest["builtin-baseline"], "Qt 动态链接，未签名依赖仅移除诊断文件名中的本机目录。"]
    share = Path(values["VCPKG_INSTALLED_DIR"]) / values["VCPKG_TARGET_TRIPLET"] / "share"
    for name in PORTS:
        port = share / name
        package = json.loads((port / "vcpkg.spdx.json").read_text(encoding="utf-8"))
        lines.append(package["name"].split()[0])
        shutil.copyfile(port / "copyright", licenses / (name + ".txt"))
    lines.extend(["", "FFmpeg 以独立进程运行。构建信息如下。", ffversion])
    (folder / "DEPENDENCIES.txt").write_text("\n".join(lines), encoding="utf-8")
    shutil.copyfile(ROOT / "LICENSE", folder / "LICENSE")
    shutil.copyfile(ROOT / "docs/PORTABLE.md", folder / "PORTABLE.md")
    guide = (ROOT / "README.md").read_text(encoding="utf-8").split("## Windows x64 构建")[0]
    guide = re.sub(r"\[([^]]+)\]\(docs/[^)]+\)", r"\1", guide)
    (folder / "README.md").write_text(guide + "\n备份与恢复图库请打开 PORTABLE.md。\n", encoding="utf-8")
    return f"PixivCollector-v{version}-windows-x64.zip"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--ffmpeg", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output) as temp:
        folder = Path(temp).resolve()
        name = stage(folder, args.build.resolve(), args.ffmpeg.resolve(strict=True))
        dest = args.output / name
        checksum = dest.with_suffix(".zip.sha256")
        if dest.exists() or checksum.exists():
            raise FileExistsError("请指定未使用的输出目录")
        with zipfile.ZipFile(dest, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            for path in sorted(folder.rglob("*")):
                if path.is_file():
                    archive.write(path, path.relative_to(folder))
        with dest.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        checksum.write_text(f"{digest}  {name}\n", encoding="ascii")
        print(digest, dest)


if __name__ == "__main__":
    main()
