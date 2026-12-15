//===--- Zandex.cpp - Zandex ToolChain Implementations ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Zandex.h"
#include "CommonArgs.h"
#include "clang/Config/config.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Options.h"
#include "llvm/Support/Path.h"

using namespace clang::driver;
using namespace clang::driver::tools;
using namespace clang::driver::toolchains;
using namespace clang;
using namespace llvm::opt;

void zandex::Linker::ConstructJob(Compilation &C, const JobAction &JA,
                                  const InputInfo &Output,
                                  const InputInfoList &Inputs,
                                  const ArgList &Args,
                                  const char *LinkingOutput) const {
  const auto &TC = static_cast<const Zandex &>(getToolChain());
  const Driver &D = TC.getDriver();
  const bool Static = Args.hasArg(options::OPT_static);
  const bool Shared = Args.hasArg(options::OPT_shared);
  const bool Relocatable = Args.hasArg(options::OPT_r);
  const bool PIE = !Shared && !Static && !Relocatable &&
                   Args.hasFlag(options::OPT_pie, options::OPT_no_pie, true);
  ArgStringList CmdArgs;

  Args.ClaimAllArgs(options::OPT_g_Group);
  Args.ClaimAllArgs(options::OPT_emit_llvm);
  Args.ClaimAllArgs(options::OPT_w);
  Args.ClaimAllArgs(options::OPT_pie);
  Args.ClaimAllArgs(options::OPT_no_pie);
  Args.claimAllArgs(options::OPT_pthread, options::OPT_pthreads);

  if (!D.SysRoot.empty())
    CmdArgs.push_back(Args.MakeArgString("--sysroot=" + D.SysRoot));

  if (Relocatable) {
    CmdArgs.push_back("-r");
  } else {
    CmdArgs.push_back("--eh-frame-hdr");
    CmdArgs.push_back("--hash-style=gnu");
    CmdArgs.push_back("-z");
    CmdArgs.push_back("relro");
    if (Static) {
      CmdArgs.push_back("-static");
    } else if (Shared) {
      CmdArgs.push_back("-shared");
    } else {
      if (PIE)
        CmdArgs.push_back("-pie");
      CmdArgs.push_back("--dynamic-linker");
      CmdArgs.push_back(Args.MakeArgString(TC.getDynamicLinker()));
    }
    if (Args.hasArg(options::OPT_rdynamic))
      CmdArgs.push_back("-export-dynamic");
  }

  CmdArgs.push_back("-o");
  CmdArgs.push_back(Output.getFilename());

  const bool StartFiles =
      !Args.hasArg(options::OPT_nostdlib, options::OPT_nostartfiles) &&
      !Relocatable;
  if (StartFiles) {
    if (!Shared)
      CmdArgs.push_back(Args.MakeArgString(TC.GetFilePath("crt1.o")));
    // compiler-rt's crtbegin.o runs the module's C++ static destructors
    // (__cxa_finalize) at exit or unload; mlibc leaves that to it.
    CmdArgs.push_back(
        Args.MakeArgString(TC.getCompilerRT(Args, "crtbegin", ToolChain::FT_Object)));
  }

  Args.addAllArgs(CmdArgs, {options::OPT_L, options::OPT_T_Group,
                            options::OPT_s, options::OPT_t, options::OPT_u_Group});
  TC.AddFilePathLibArgs(Args, CmdArgs);

  if (D.isUsingLTO()) {
    assert(!Inputs.empty() && "Must have at least one input.");
    auto Input = llvm::find_if(
        Inputs, [](const InputInfo &II) -> bool { return II.isFilename(); });
    if (Input == Inputs.end())
      Input = Inputs.begin();
    addLTOOptions(TC, Args, CmdArgs, Output, *Input,
                  D.getLTOMode() == LTOK_Thin);
  }

  addLinkerCompressDebugSectionsOption(TC, Args, CmdArgs);
  AddLinkerInputs(TC, Inputs, Args, CmdArgs, JA);

  if (!Args.hasArg(options::OPT_nostdlib, options::OPT_nodefaultlibs) &&
      !Relocatable) {
    if (D.CCCIsCXX() && TC.ShouldLinkCXXStdlib(Args))
      TC.AddCXXStdlibLibArgs(Args, CmdArgs);
    Args.ClaimAllArgs(options::OPT_stdlib_EQ);
    AddRunTimeLibs(TC, D, CmdArgs, Args);
    CmdArgs.push_back("-lc");
    AddRunTimeLibs(TC, D, CmdArgs, Args);
  }

  if (StartFiles)
    CmdArgs.push_back(
        Args.MakeArgString(TC.getCompilerRT(Args, "crtend", ToolChain::FT_Object)));

  TC.addProfileRTLibs(Args, CmdArgs);

  const char *Exec = Args.MakeArgString(TC.GetLinkerPath());
  C.addCommand(std::make_unique<Command>(JA, *this,
                                         ResponseFileSupport::AtFileCurCP(),
                                         Exec, CmdArgs, Inputs, Output));
}

Zandex::Zandex(const Driver &D, const llvm::Triple &Triple,
               const ArgList &Args)
    : Generic_ELF(D, Triple, Args) {
  getFilePaths().push_back(concat(getDriver().SysRoot, "/System/Libraries"));
}

void Zandex::AddClangSystemIncludeArgs(const ArgList &DriverArgs,
                                       ArgStringList &CC1Args) const {
  const Driver &D = getDriver();
  if (DriverArgs.hasArg(options::OPT_nostdinc))
    return;
  if (!DriverArgs.hasArg(options::OPT_nobuiltininc)) {
    SmallString<128> Dir(D.ResourceDir);
    llvm::sys::path::append(Dir, "include");
    addSystemInclude(DriverArgs, CC1Args, Dir.str());
  }
  if (DriverArgs.hasArg(options::OPT_nostdlibinc))
    return;
  addExternCSystemInclude(DriverArgs, CC1Args,
                          concat(D.SysRoot, "/System/Headers"));
}

void Zandex::addLibCxxIncludePaths(const ArgList &DriverArgs,
                                   ArgStringList &CC1Args) const {
  addSystemInclude(DriverArgs, CC1Args,
                   concat(getDriver().SysRoot, "/System/Headers/c++/v1"));
}

void Zandex::AddCXXStdlibLibArgs(const ArgList &Args,
                                 ArgStringList &CmdArgs) const {
  switch (GetCXXStdlibType(Args)) {
  case ToolChain::CST_Libcxx:
    CmdArgs.push_back("-lc++");
    CmdArgs.push_back("-lc++abi");
    break;
  case ToolChain::CST_Libstdcxx:
    CmdArgs.push_back("-lstdc++");
    break;
  }
}

Tool *Zandex::buildLinker() const { return new tools::zandex::Linker(*this); }
