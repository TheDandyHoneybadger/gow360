#!/usr/bin/env python3
"""Builds the Xbox 360 project folder for one game, for one of two SDKs:

- --sdk xsdk (default): xsdk, the open-source homebrew SDK (github.com/xenosworks/xsdk), GCC on
  Linux/WSL: a CMake project in build/xenon/<ID> that makes gow360.xex for RGH/JTAG consoles.
- --sdk xdk: Microsoft's Xbox 360 SDK: a Visual Studio 2010 solution in build/x360/<ID> that
  makes default.xex.

Either compiles the recompiled C of build/gen/<GAME>_full, the runtime and its third-party
decoders, and fills a deploy folder (image.bin) to copy next to the .xex.

Run it after the normal PC build of that game (the launcher's Build button): that is what
recompiles the game (build/gen/...) and downloads the decoders (build/deps/...).

    python3 tools/make_x360_project.py --game coo                 # Chains of Olympus, xsdk
    python3 tools/make_x360_project.py --game gos                 # Ghost of Sparta, xsdk
    python3 tools/make_x360_project.py --game coo --sdk xdk       # Visual Studio 2010 + XDK

See docs/XBOX360.md.
"""
from __future__ import annotations

import argparse
import shutil
import sys
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GAMES = {"coo": "UCUS98653", "gos": "UCUS98737"}

# Runtime files the console build leaves out: the PC disc tool, the H.264 decoder (movies are
# skipped on the 360 for now), xBRZ (hardware renderer only) and the PRX decrypter (PC tool).
RUNTIME_SKIP = {"gow_disc.c", "rt_h264dec.cpp", "rt_xbrz.cpp", "rt_prx.cpp"}

# libkirk reads and writes some little-endian fields with native u32 accesses. On the
# big-endian 360 those must be byte-assembled; everything else in the library is either
# byte-oriented (AES, SHA-1) or written and read back by itself (the KIRK command headers).
KIRK_LE = '''
/* Xbox 360 (big-endian): little-endian fields of PGD headers and of the key buffers */
#define KIRK_LE32_GET(p) ((u32)((const u8 *)(p))[0] | ((u32)((const u8 *)(p))[1] << 8) | \\
                          ((u32)((const u8 *)(p))[2] << 16) | ((u32)((const u8 *)(p))[3] << 24))
#define KIRK_LE32_PUT(p, v) do { u32 v_ = (u32)(v); u8 *q_ = (u8 *)(p); q_[0] = (u8)v_; q_[1] = (u8)(v_ >> 8); \\
                                 q_[2] = (u8)(v_ >> 16); q_[3] = (u8)(v_ >> 24); } while (0)
'''
KIRK_PATCHES = [
    ("*(u32*)(tmp1+0x0c) = ckey->seed-1;", "KIRK_LE32_PUT(tmp1+0x0c, ckey->seed-1);"),
    ("*(u32*)(kbuf+0x14+i+12) = ckey->seed;", "KIRK_LE32_PUT(kbuf+0x14+i+12, ckey->seed);"),
    ("pgd->key_index = *(u32*)(pgd_buf+4);", "pgd->key_index = KIRK_LE32_GET(pgd_buf+4);"),
    ("pgd->drm_type  = *(u32*)(pgd_buf+8);", "pgd->drm_type  = KIRK_LE32_GET(pgd_buf+8);"),
    ("pgd->data_size   = *(u32*)(pgd_buf+0x44);", "pgd->data_size   = KIRK_LE32_GET(pgd_buf+0x44);"),
    ("pgd->block_size  = *(u32*)(pgd_buf+0x48);", "pgd->block_size  = KIRK_LE32_GET(pgd_buf+0x48);"),
    ("pgd->data_offset = *(u32*)(pgd_buf+0x4c);", "pgd->data_offset = KIRK_LE32_GET(pgd_buf+0x4c);"),
]

LIBS_RELEASE = "xapilib.lib;d3d9.lib;d3dx9.lib;xgraphics.lib;xboxkrnl.lib;xnet.lib;xaudio2.lib;x3daudio.lib;xmcore.lib;vcomp.lib"
LIBS_DEBUG = "xapilibd.lib;d3d9d.lib;d3dx9d.lib;xgraphicsd.lib;xboxkrnl.lib;xnetd.lib;xaudiod2.lib;x3daudiod.lib;xmcored.lib;xbdm.lib;vcompd.lib"
WARNINGS_OFF = "4100;4102;4018;4244;4267;4305;4996;4127;4389;4146;4554"


def win(p: Path, base: Path) -> str:
    """A path relative to the project folder, with backslashes (MSBuild on Windows)."""
    import os
    return os.path.relpath(p, base).replace("/", "\\")


def fetch_pinned(name: str, dst: Path) -> None:
    """Downloads <name> (AT3 or KIRK) as CMakeLists.txt pins it: each file from its URL, checked by SHA-256.
    Lets the console build run without the PC build having fetched build/deps first."""
    import hashlib
    import re
    import urllib.request
    cm = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    url = re.search(rf'set\({name}_URL "([^"]+)"\)', cm).group(1)
    files = re.findall(r"^\s*([\w.]+)=([0-9a-f]{64})\s*$", re.search(rf"set\({name}_FILES\n(.*?)\)", cm, re.S).group(1), re.M)
    dst.mkdir(parents=True, exist_ok=True)
    for fname, sha in files:
        f = dst / fname
        if f.exists() and hashlib.sha256(f.read_bytes()).hexdigest() == sha:
            continue
        for attempt in range(3):
            try:
                data = urllib.request.urlopen(f"{url}/{fname}", timeout=60).read()
                break
            except OSError as e:
                if attempt == 2:
                    sys.exit(f"download {url}/{fname}: {e}")
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit(f"{fname}: SHA-256 differs from CMakeLists.txt's pin")
        f.write_bytes(data)
        print(f"  baixado {name.lower()}: {fname}")


def write_if_changed(p: Path, data: bytes) -> None:
    """Writes p only when its bytes change, so an incremental build recompiles only what changed."""
    if p.exists() and p.read_bytes() == data:
        return
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)


def sync_tree(src: Path, dst: Path) -> None:
    """dst becomes a copy of src; files already the same are left alone (their times too)."""
    want = {f.relative_to(src) for f in src.rglob("*") if f.is_file()}
    if dst.exists():
        for f in [f for f in dst.rglob("*") if f.is_file()]:
            if f.relative_to(dst) not in want:
                f.unlink()
    for rel in want:
        write_if_changed(dst / rel, (src / rel).read_bytes())


def copy_at3(src: Path, dst: Path) -> list[Path]:
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp) / "at3"
        _copy_at3(src, t)
        sync_tree(t, dst)
    return sorted(dst.glob("*.cpp"))


def _copy_at3(src: Path, dst: Path) -> None:
    shutil.copytree(src, dst)
    shutil.copy2(ROOT / "runtime" / "x360" / "at3" / "intreadwrite.h", dst / "intreadwrite.h")
    # compat.h's big-endian-to-native swap is fixed to a little-endian host (ATRAC3 descrambling)
    c = dst / "compat.h"
    s = c.read_text(encoding="latin-1")
    old = "#define av_be2ne32(x) AV_BSWAP32C((x))"
    if old in s:
        s = s.replace(old, "#if defined(_XBOX) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)\n"
                           "#define av_be2ne32(x) (x)\n#else\n" + old + "\n#endif")
        c.write_text(s, encoding="latin-1")


def copy_kirk(src: Path, dst: Path) -> list[Path]:
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp) / "kirk"
        _copy_kirk(src, t)
        sync_tree(t, dst)
    return sorted(dst.glob("*.c"))


def _copy_kirk(src: Path, dst: Path) -> None:
    shutil.copytree(src, dst)
    p = dst / "amctrl.c"
    s = p.read_text(encoding="latin-1")
    for old, new in KIRK_PATCHES:
        if old not in s:
            sys.exit(f"libkirk/amctrl.c changed: cannot find `{old}` (the patch list needs updating)")
        s = s.replace(old, new)
    first_fn = s.index("static int do_kirk4")
    s = s[:first_fn] + KIRK_LE + "\n" + s[first_fn:]
    p.write_text(s, encoding="latin-1")


def item_group(files: list[Path], base: Path) -> str:
    return "\n".join(f'    <ClCompile Include="{win(f, base)}" />' for f in files)


def config_block(cfg: str, base: Path, incs: list[Path], force: Path) -> str:
    debug = cfg == "Debug"
    defs = ("_DEBUG" if debug else "NDEBUG") + ";_XBOX;_CRT_SECURE_NO_WARNINGS;%(PreprocessorDefinitions)"
    opt = "Disabled" if debug else "Full"
    inc = ";".join(win(i, base) for i in incs) + ";%(AdditionalIncludeDirectories)"
    return f"""  <ItemDefinitionGroup Condition="'$(Configuration)|$(Platform)'=='{cfg}|Xbox 360'">
    <ClCompile>
      <PreprocessorDefinitions>{defs}</PreprocessorDefinitions>
      <AdditionalIncludeDirectories>{inc}</AdditionalIncludeDirectories>
      <ForcedIncludeFiles>{win(force, base)}</ForcedIncludeFiles>
      <CompileAs>CompileAsCpp</CompileAs>
      <Optimization>{opt}</Optimization>
      <FunctionLevelLinking>true</FunctionLevelLinking>
      <StringPooling>true</StringPooling>
      <FloatingPointModel>Precise</FloatingPointModel>
      <WarningLevel>Level3</WarningLevel>
      <DisableSpecificWarnings>{WARNINGS_OFF}</DisableSpecificWarnings>
      <DebugInformationFormat>ProgramDatabase</DebugInformationFormat>
      <AdditionalOptions>/bigobj %(AdditionalOptions)</AdditionalOptions>
      <MultiProcessorCompilation>true</MultiProcessorCompilation>
    </ClCompile>
    <Link>
      <AdditionalDependencies>{LIBS_DEBUG if debug else LIBS_RELEASE};%(AdditionalDependencies)</AdditionalDependencies>
      <GenerateDebugInformation>true</GenerateDebugInformation>
      <OptimizeReferences>{"false" if debug else "true"}</OptimizeReferences>
      <EnableCOMDATFolding>{"false" if debug else "true"}</EnableCOMDATFolding>
    </Link>
  </ItemDefinitionGroup>"""


TITLE_IDS = {"UCUS98653": "0x474F5731", "UCUS98737": "0x474F5732"}  # "GOW1", "GOW2": saves kept apart
TITLE_NAMES = {"UCUS98653": "God of War: Chains of Olympus", "UCUS98737": "God of War: Ghost of Sparta"}


def make_xsdk(gid: str, gen: Path, deps: Path, out: Path) -> None:
    """A CMake project for xsdk's toolchain file: gow360.xex from the runtime, the game's C, the
    ATRAC decoder and libkirk (both copied in and patched for the big-endian CPU)."""
    out.mkdir(parents=True, exist_ok=True)
    copy_at3(deps / "at3_standalone", out / "at3")
    copy_kirk(deps / "libkirk", out / "kirk")
    rt = (ROOT / "runtime").as_posix()
    cm = f"""# Generated by tools/make_x360_project.py for {gid}: regenerate instead of editing.
# Build (Linux or WSL, with xsdk built as its docs/GETTING_STARTED.md says):
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$HOME/xsdk/cmake/xsdk.cmake -DCMAKE_BUILD_TYPE=Release
#   cmake --build build
cmake_minimum_required(VERSION 3.25)
project(gow360 C CXX)

set(RT "{rt}")
set(GEN "{gen.as_posix()}")
file(GLOB RT_SOURCES CONFIGURE_DEPENDS "${{RT}}/rt_*.c")
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS "${{GEN}}/*.c")
file(GLOB AT3_SOURCES CONFIGURE_DEPENDS "${{CMAKE_CURRENT_SOURCE_DIR}}/at3/*.cpp")
file(GLOB KIRK_SOURCES CONFIGURE_DEPENDS "${{CMAKE_CURRENT_SOURCE_DIR}}/kirk/*.c")

add_executable(gow360 ${{RT_SOURCES}} "${{RT}}/rt_at3dec.cpp" "${{RT}}/x360/xenon/rt_xenon_main.c"
	${{GEN_SOURCES}} ${{AT3_SOURCES}} ${{KIRK_SOURCES}})
set_target_properties(gow360 PROPERTIES C_STANDARD 17 C_EXTENSIONS ON CXX_STANDARD 17)
target_include_directories(gow360 PRIVATE "${{RT}}" "${{RT}}/x360/include" "${{GEN}}"
	"${{CMAKE_CURRENT_SOURCE_DIR}}/at3" "${{RT}}/at3shim" "${{CMAKE_CURRENT_SOURCE_DIR}}/kirk")
# as the PC build: no strict aliasing, no fused multiply-add (the PSP rounds each step), and
# no warnings from the generated code or the decoders
target_compile_options(gow360 PRIVATE -O2 -fno-strict-aliasing -ffp-contract=off -w)
# Build profiles (-DGOW360_PERFIL=..., build.sh's first argument), each in its own build folder:
#   padrao  -O2 everywhere (the build as it always was)
#   rapido  -O3 for the runtime and the decoders (renderer, vertex work, audio); the game's code
#           stays -O2: it is far bigger than the Xenon's 32 KB instruction cache, and -O3 grows it
#   lto     rapido + link-time optimization (inlines across files; needs a few GB of RAM to link)
set(GOW360_PERFIL "padrao" CACHE STRING "padrao, rapido or lto")
set_property(CACHE GOW360_PERFIL PROPERTY STRINGS padrao rapido lto)
if(GOW360_PERFIL STREQUAL "rapido" OR GOW360_PERFIL STREQUAL "lto")
	set_source_files_properties(${{RT_SOURCES}} "${{RT}}/rt_at3dec.cpp" "${{RT}}/x360/xenon/rt_xenon_main.c"
		${{AT3_SOURCES}} PROPERTIES COMPILE_OPTIONS "-O3")
elseif(NOT GOW360_PERFIL STREQUAL "padrao")
	message(FATAL_ERROR "GOW360_PERFIL: ${{GOW360_PERFIL}} (padrao, rapido or lto)")
endif()
if(GOW360_PERFIL STREQUAL "lto")
	target_compile_options(gow360 PRIVATE -flto=auto -fno-fat-lto-objects)
	target_link_options(gow360 PRIVATE -flto=auto -O2 -fno-strict-aliasing -ffp-contract=off -w)
endif()
message(STATUS "gow360: perfil ${{GOW360_PERFIL}}")
# blit.vert/blit.frag, ge.vert/ge.frag -> gow360_shaders.h (Xenos microcode, compiled by xost at build time)
xsdk_add_shaders(gow360 "${{RT}}/x360/xenon/blit.vert" "${{RT}}/x360/xenon/blit.frag"
                 "${{RT}}/x360/xenon/ge.vert" "${{RT}}/x360/xenon/ge.frag" "${{RT}}/x360/xenon/ge_tl.vert" "${{RT}}/x360/xenon/stencil.frag"
                 "${{RT}}/x360/xenon/restore.frag")
xsdk_add_xex(gow360 TITLE_ID {TITLE_IDS.get(gid, "0x474F5730")} NAME "{TITLE_NAMES.get(gid, "God of War")}" VERSION 1.0.0.0)
"""
    write_if_changed(out / "CMakeLists.txt", cm.encode("utf-8"))
    write_if_changed(out / "build.sh", (
        "#!/bin/sh\n"
        "# Builds gow360.xex with xsdk: sh build.sh [padrao|rapido|lto] (default padrao)\n"
        "# XSDK: where xsdk is (default ~/xsdk); XSDK_GCC: its toolchain (default ~/xsdk-gcc)\n"
        "set -e\n"
        "cd \"$(dirname \"$0\")\"\n"
        "PERFIL=${1:-padrao}\n"
        "case \"$PERFIL\" in padrao|rapido|lto) ;; *) echo \"perfil desconhecido: $PERFIL (padrao, rapido, lto)\" >&2; exit 1 ;; esac\n"
        "XSDK=${XSDK:-$HOME/xsdk}\n"
        "B=build-$PERFIL  # one folder per profile: switching back rebuilds nothing\n"
        "cmake -S . -B \"$B\" -G Ninja -DCMAKE_TOOLCHAIN_FILE=\"$XSDK/cmake/xsdk.cmake\" -DCMAKE_BUILD_TYPE=Release \\\n"
        "  -DXSDK_TOOLCHAIN=\"${XSDK_GCC:-$HOME/xsdk-gcc}\" -DGOW360_PERFIL=\"$PERFIL\"\n"
        "cmake --build \"$B\"\n"
        "cp \"$B/gow360.xex\" deploy/gow360.xex\n"
        "cp \"$B/gow360.xex\" \"deploy/gow360_$PERFIL.xex\"\n"
        "echo \"pronto ($PERFIL): deploy/gow360.xex (e gow360_$PERFIL.xex); junte a ISO\"\n").encode("utf-8"))
    (out / "build.sh").chmod(0o755)
    deploy = out / "deploy"
    deploy.mkdir(exist_ok=True)
    write_if_changed(deploy / "image.bin", (gen / "image.bin").read_bytes())
    write_if_changed(deploy / "LEIA-ME.txt", (
        "Copie esta pasta inteira para o HDD do Xbox 360 (ex.: Hdd1:\\Games\\GoW360\\) e junte:\n"
        f"  {gid}.iso  <- a ISO do seu UMD (ou game.iso)\n"
        "gow360.xex entra aqui sozinho pelo build.sh (gow360_<perfil>.xex: o mesmo, com o nome do perfil).\n"
        "Saves: ms0\\PSP\\SAVEDATA (criada sozinha). Log: gow360.log.\n"
        "Rode pelo Aurora/FSD/XeXMenu (RGH/JTAG). Para sair: segure Back+Start+LB+RB por 2 s.\n").encode("utf-8"))
    print(f"projeto xsdk: {out / 'CMakeLists.txt'}")
    print(f"  compile:  sh {out / 'build.sh'} [padrao|rapido|lto]   (Linux/WSL com o xsdk)")
    print(f"deploy:    {deploy}  (image.bin + LEIA-ME.txt; o build.sh poe o gow360.xex; junte a ISO)")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", choices=sorted(GAMES), help="coo (Chains of Olympus) or gos (Ghost of Sparta)")
    ap.add_argument("--id", help="disc ID instead of --game (a regional release built by the launcher)")
    ap.add_argument("--deps", default=str(ROOT / "build" / "deps"), help="third-party sources (default build/deps)")
    ap.add_argument("--sdk", choices=["xsdk", "xdk"], default="xsdk", help="xsdk (open source, default) or xdk (Microsoft)")
    ap.add_argument("--out", help="project folder (default build/xenon/<ID> for xsdk, build/x360/<ID> for xdk)")
    a = ap.parse_args()
    gid = a.id or (GAMES[a.game] if a.game else None)
    if not gid:
        ap.error("give --game or --id")

    gen = ROOT / "build" / "gen" / f"{gid}_full"
    gen_c = sorted(gen.glob("*.c"))
    if not gen_c or not (gen / "image.bin").exists():
        sys.exit(f"{gen}: no recompiled C or image.bin; build the game on the PC first (launcher: Build)")
    deps = Path(a.deps)
    fetch_pinned("AT3", deps / "at3_standalone")
    fetch_pinned("KIRK", deps / "libkirk")

    if a.sdk == "xsdk":
        make_xsdk(gid, gen, deps, Path(a.out) if a.out else ROOT / "build" / "xenon" / gid)
        return 0

    out = Path(a.out) if a.out else ROOT / "build" / "x360" / gid
    out.mkdir(parents=True, exist_ok=True)
    at3_src = copy_at3(deps / "at3_standalone", out / "at3")
    kirk_src = copy_kirk(deps / "libkirk", out / "kirk")

    rt = ROOT / "runtime"
    runtime_src = sorted(p for p in list(rt.glob("*.c")) + list(rt.glob("*.cpp")) if p.name not in RUNTIME_SKIP)
    runtime_src.append(rt / "x360" / "rt_x360_main.c")
    incs = [rt / "x360" / "include", rt, gen, out / "at3", rt / "at3shim", out / "kirk"]
    force = rt / "x360" / "rt_x360_force.h"

    guid = "{" + str(uuid.uuid5(uuid.NAMESPACE_URL, "gow360/" + gid)).upper() + "}"
    proj = f"""<?xml version="1.0" encoding="utf-8"?>
<!-- Generated by tools/make_x360_project.py for {gid}: regenerate instead of editing. -->
<Project DefaultTargets="Build" ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup Label="ProjectConfigurations">
    <ProjectConfiguration Include="Debug|Xbox 360"><Configuration>Debug</Configuration><Platform>Xbox 360</Platform></ProjectConfiguration>
    <ProjectConfiguration Include="Release|Xbox 360"><Configuration>Release</Configuration><Platform>Xbox 360</Platform></ProjectConfiguration>
  </ItemGroup>
  <PropertyGroup Label="Globals">
    <ProjectGuid>{guid}</ProjectGuid>
    <RootNamespace>gow360</RootNamespace>
    <Keyword>Xbox360Proj</Keyword>
  </PropertyGroup>
  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.Default.props" />
  <PropertyGroup Condition="'$(Configuration)|$(Platform)'=='Debug|Xbox 360'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>true</UseDebugLibraries>
    <CharacterSet>MultiByte</CharacterSet>
  </PropertyGroup>
  <PropertyGroup Condition="'$(Configuration)|$(Platform)'=='Release|Xbox 360'" Label="Configuration">
    <ConfigurationType>Application</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <WholeProgramOptimization>false</WholeProgramOptimization>
    <CharacterSet>MultiByte</CharacterSet>
  </PropertyGroup>
  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.props" />
  <PropertyGroup>
    <OutDir>$(ProjectDir)$(Configuration)\\</OutDir>
    <IntDir>$(ProjectDir)obj\\$(Configuration)\\</IntDir>
    <TargetName>default</TargetName>
  </PropertyGroup>
{config_block("Debug", out, incs, force)}
{config_block("Release", out, incs, force)}
  <ItemGroup>
{item_group(runtime_src, out)}
  </ItemGroup>
  <ItemGroup>
{item_group(gen_c, out)}
  </ItemGroup>
  <ItemGroup>
{item_group(at3_src, out)}
  </ItemGroup>
  <ItemGroup>
{item_group(kirk_src, out)}
  </ItemGroup>
  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.targets" />
</Project>
"""
    (out / "gow360.vcxproj").write_text(proj, encoding="utf-8")

    sln_guid = "{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}"
    sln = f"""
Microsoft Visual Studio Solution File, Format Version 11.00
# Visual Studio 2010
Project("{sln_guid}") = "gow360", "gow360.vcxproj", "{guid}"
EndProject
Global
	GlobalSection(SolutionConfigurationPlatforms) = preSolution
		Debug|Xbox 360 = Debug|Xbox 360
		Release|Xbox 360 = Release|Xbox 360
	EndGlobalSection
	GlobalSection(ProjectConfigurationPlatforms) = postSolution
		{guid}.Debug|Xbox 360.ActiveCfg = Debug|Xbox 360
		{guid}.Debug|Xbox 360.Build.0 = Debug|Xbox 360
		{guid}.Release|Xbox 360.ActiveCfg = Release|Xbox 360
		{guid}.Release|Xbox 360.Build.0 = Release|Xbox 360
	EndGlobalSection
EndGlobal
"""
    (out / "gow360.sln").write_text(sln, encoding="utf-8")

    deploy = out / "deploy"
    deploy.mkdir(exist_ok=True)
    shutil.copy2(gen / "image.bin", deploy / "image.bin")
    (deploy / "LEIA-ME.txt").write_text(
        "Copie esta pasta inteira para o HDD do Xbox 360 (ex.: Hdd1:\\Games\\GoW360\\) e junte:\n"
        f"  default.xex    <- build\\x360\\{gid}\\Release\\default.xex\n"
        f"  {gid}.iso  <- a ISO do seu UMD (ou game.iso)\n"
        "Saves: ms0\\PSP\\SAVEDATA (criada sozinha). Log: gow_log.txt.\n"
        "Rode pelo Aurora/FSD/XeXMenu. Para sair: segure Back+Start+LB+RB por 2 s.\n",
        encoding="utf-8")

    print(f"projeto: {out / 'gow360.sln'}")
    print(f"  {len(runtime_src)} arquivos do runtime, {len(gen_c)} do jogo, {len(at3_src)} do ATRAC, {len(kirk_src)} do libkirk")
    print(f"deploy:  {deploy}  (image.bin + LEIA-ME.txt; junte default.xex e a ISO)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
