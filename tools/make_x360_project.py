#!/usr/bin/env python3
"""Builds the Xbox 360 project folder for one game: a Visual Studio 2010 solution for the XDK
(Platform "Xbox 360") that compiles the recompiled C of build/gen/<GAME>_full, the runtime and
its third-party decoders into default.xex, plus the deploy folder (image.bin) to copy next to it.

Run it after the normal PC build of that game (the launcher's Build button): that is what
recompiles the game (build/gen/...) and downloads the decoders (build/deps/...).

    python tools/make_x360_project.py --game coo      # Chains of Olympus
    python tools/make_x360_project.py --game gos      # Ghost of Sparta

Then open build/x360/<GAME>/gow360.sln in Visual Studio 2010 with the Xbox 360 SDK and build
Release. See docs/XBOX360.md.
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


def copy_at3(src: Path, dst: Path) -> list[Path]:
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst)
    shutil.copy2(ROOT / "runtime" / "x360" / "at3" / "intreadwrite.h", dst / "intreadwrite.h")
    return sorted(dst.glob("*.cpp"))


def copy_kirk(src: Path, dst: Path) -> list[Path]:
    if dst.exists():
        shutil.rmtree(dst)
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
    return sorted(dst.glob("*.c"))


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


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", choices=sorted(GAMES), help="coo (Chains of Olympus) or gos (Ghost of Sparta)")
    ap.add_argument("--id", help="disc ID instead of --game (a regional release built by the launcher)")
    ap.add_argument("--deps", default=str(ROOT / "build" / "deps"), help="third-party sources (default build/deps)")
    ap.add_argument("--out", help="project folder (default build/x360/<ID>)")
    a = ap.parse_args()
    gid = a.id or (GAMES[a.game] if a.game else None)
    if not gid:
        ap.error("give --game or --id")

    gen = ROOT / "build" / "gen" / f"{gid}_full"
    gen_c = sorted(gen.glob("*.c"))
    if not gen_c or not (gen / "image.bin").exists():
        sys.exit(f"{gen}: no recompiled C or image.bin; build the game on the PC first (launcher: Build)")
    deps = Path(a.deps)
    for d in ("at3_standalone", "libkirk"):
        if not (deps / d).is_dir():
            sys.exit(f"{deps / d} is missing; build the game on the PC first (it downloads the decoders)")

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
