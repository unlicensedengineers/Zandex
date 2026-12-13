#!/usr/bin/env python3
"""Source changes for Prism Launcher on Zandex (tools/build-prism.sh).

  python3 patch-prism.py PRISM_SOURCE_DIR

Each fix replaces one exact piece of text, once; a source that already has it
is left alone, and a fix whose text is missing stops the build.
"""
import os
import sys

FIXES = [
    # Qt DBus is optional: Zandex's Qt has none, and Prism's code already
    # builds without it (WITH_QTDBUS is set only when the target exists).
    ("CMakeLists.txt",
     "    find_package(Qt6 COMPONENTS DBus HINTS /opt/qt/*/*/lib/cmake)\n"
     "    list(APPEND Launcher_QT_DBUS Qt6::DBus)\n",
     "    find_package(Qt6 COMPONENTS DBus HINTS /opt/qt/*/*/lib/cmake)\n"
     "    if(TARGET Qt6::DBus)  # Zandex\n"
     "        list(APPEND Launcher_QT_DBUS Qt6::DBus)\n"
     "    endif()\n"),
    # The Java helpers (the game's launcher and the Java checker) target Java 7,
    # which today's javac (JDK 25 on the build machine) refuses; 8 is the
    # oldest it builds, and Zandex's Java is 21 or 25.
    ("libraries/launcher/CMakeLists.txt",
     "set(CMAKE_JAVA_COMPILE_FLAGS -target 7 -source 7)",
     "set(CMAKE_JAVA_COMPILE_FLAGS -target 8 -source 8 -Xlint:-options)"),
    ("libraries/javacheck/CMakeLists.txt",
     "set(CMAKE_JAVA_COMPILE_FLAGS -target 7 -source 7 -Xlint:deprecation -Xlint:unchecked)",
     "set(CMAKE_JAVA_COMPILE_FLAGS -target 8 -source 8 -Xlint:-options -Xlint:deprecation -Xlint:unchecked)"),
    # The RAM (the wizard's and the instance's memory limits): there is no
    # /proc/meminfo; mlibc's sysconf asks the kernel.
    ("launcher/HardwareInfo.cpp",
     "uint64_t HardwareInfo::totalRamMiB()\n{\n    return readMemInfo(\"MemTotal\");\n}\n\n"
     "uint64_t HardwareInfo::availableRamMiB()\n{\n    return readMemInfo(\"MemAvailable\");\n}\n",
     "#ifdef __INSTANTOS__  // Zandex\n#include <unistd.h>\n"
     "uint64_t HardwareInfo::totalRamMiB()\n{\n"
     "    return uint64_t(sysconf(_SC_PHYS_PAGES)) * uint64_t(sysconf(_SC_PAGESIZE)) / (1024 * 1024);\n}\n\n"
     "uint64_t HardwareInfo::availableRamMiB()\n{\n"
     "    return uint64_t(sysconf(_SC_AVPHYS_PAGES)) * uint64_t(sysconf(_SC_PAGESIZE)) / (1024 * 1024);\n}\n"
     "#else\n"
     "uint64_t HardwareInfo::totalRamMiB()\n{\n    return readMemInfo(\"MemTotal\");\n}\n\n"
     "uint64_t HardwareInfo::availableRamMiB()\n{\n    return readMemInfo(\"MemAvailable\");\n}\n"
     "#endif\n"),
    # Minecraft with Zandex's natives (tools/prism-port/ZandexNatives.h): LWJGL
    # looks in org.lwjgl.librarypath first, JNA in jna.boot.library.path.
    ("launcher/minecraft/MinecraftInstance.cpp",
     "#include \"MinecraftInstance.h\"\n",
     "#include \"MinecraftInstance.h\"\n#ifdef __INSTANTOS__\n#include \"ZandexNatives.h\"\n#endif\n"),
    ("launcher/minecraft/MinecraftInstance.cpp",
     "        args << \"--add-opens\" << \"java.base/java.net=ALL-UNNAMED\";\n\n    return args;\n}\n",
     "        args << \"--add-opens\" << \"java.base/java.net=ALL-UNNAMED\";\n\n"
     "#ifdef __INSTANTOS__\n"
     "    args.append(zandex::nativeArguments(m_components->getComponentVersion(\"org.lwjgl3\"),\n"
     "                                        m_components->getProfile() ? m_components->getProfile()->getLibraries() : QList<LibraryPtr>{}));\n"
     "#endif\n"
     "    return args;\n}\n"),
    # LWJGL takes a library from the classpath before org.lwjgl.librarypath:
    # Mojang's natives jars (glibc builds, on the classpath since 1.19) stay off it.
    ("launcher/minecraft/MinecraftInstance.cpp",
     "    profile->getLibraryFiles(runtimeContext(), jars, nativeJars, getLocalLibraryPath(), binRoot());\n    return jars;\n}\n\nQString MinecraftInstance::getMainClass",
     "    profile->getLibraryFiles(runtimeContext(), jars, nativeJars, getLocalLibraryPath(), binRoot());\n"
     "#ifdef __INSTANTOS__\n"
     "    if (!m_components->getComponentVersion(\"org.lwjgl3\").isEmpty())\n"
     "        jars.erase(std::remove_if(jars.begin(), jars.end(), zandex::isMojangNativesJar), jars.end());\n"
     "#endif\n"
     "    return jars;\n}\n\nQString MinecraftInstance::getMainClass"),
    # Mojang's LWJGL natives (glibc) are not unpacked; Zandex's go in their place.
    ("launcher/minecraft/launch/ExtractNatives.cpp",
     "#include \"FileSystem.h\"\n",
     "#include \"FileSystem.h\"\n#ifdef __INSTANTOS__\n#include \"minecraft/PackProfile.h\"\n#include \"minecraft/ZandexNatives.h\"\n#endif\n"),
    ("launcher/minecraft/launch/ExtractNatives.cpp",
     "    auto toExtract = instance->getNativeJars();\n    if (toExtract.isEmpty()) {\n",
     "    auto toExtract = instance->getNativeJars();\n"
     "#ifdef __INSTANTOS__\n"
     "    {\n"
     "        QString lwjgl = instance->getPackProfile()->getComponentVersion(\"org.lwjgl3\");\n"
     "        if (!lwjgl.isEmpty()) {\n"
     "            QString used;\n"
     "            QString dir = zandex::lwjglDir(lwjgl, &used);\n"
     "            toExtract.erase(std::remove_if(toExtract.begin(), toExtract.end(), zandex::isMojangNativesJar),\n"
     "                            toExtract.end());\n"
     "            if (dir.isEmpty()) {\n"
     "                emit logLine(tr(\"No LWJGL natives for Zandex: install lwjgl-natives from the Store.\"), MessageLevel::Fatal);\n"
     "                emitFailed(tr(\"No LWJGL natives for Zandex: install lwjgl-natives from the Store.\"));\n"
     "                return;\n"
     "            }\n"
     "            emit logLine(used == lwjgl.section('-', 0, 0)\n"
     "                             ? QString(\"Zandex: LWJGL %1 natives from %2\").arg(lwjgl, dir)\n"
     "                             : QString(\"Zandex: no natives for LWJGL %1, using %2's from %3\").arg(lwjgl, used, dir),\n"
     "                         used == lwjgl.section('-', 0, 0) ? MessageLevel::Launcher : MessageLevel::Warning);\n"
     "            auto out = instance->getNativePath();\n"
     "            FS::ensureFolderPathExists(out);\n"
     "            for (const auto& f : QDir(dir).entryInfoList({ \"*.so*\" }, QDir::Files)) {\n"
     "                QFile::remove(FS::PathCombine(out, f.fileName()));\n"
     "                QFile::copy(f.absoluteFilePath(), FS::PathCombine(out, f.fileName()));\n"
     "            }\n"
     "        }\n"
     "    }\n"
     "#endif\n"
     "    if (toExtract.isEmpty()) {\n"),
    # Java: the Store's jdk items for one account land in ~/.local/lib/jvm.
    ("launcher/java/JavaUtils.cpp",
     "    scanJavaDirs(FS::PathCombine(home, \".jdks\"));\n",
     "    scanJavaDirs(FS::PathCombine(home, \".jdks\"));\n"
     "#ifdef __INSTANTOS__\n    scanJavaDirs(FS::PathCombine(home, \".local/lib/jvm\"));\n#endif\n"),
]

# Files Prism does not have: name in the source tree, file beside this script.
NEW_FILES = {
    "launcher/minecraft/ZandexNatives.h": "ZandexNatives.h",
}


def main():
    root = sys.argv[1]
    here = os.path.dirname(os.path.abspath(__file__))
    for rel, name in NEW_FILES.items():
        with open(os.path.join(here, name), encoding="utf-8") as f:
            want = f.read()
        path = os.path.join(root, rel)
        if os.path.exists(path) and open(path, encoding="utf-8").read() == want:
            continue
        with open(path, "w", encoding="utf-8") as f:
            f.write(want)
        print("patch-prism: %s (new)" % rel)
    for rel, old, new in FIXES:
        path = os.path.join(root, rel)
        with open(path, encoding="utf-8") as f:
            text = f.read()
        if new in text:
            continue
        if text.count(old) != 1:
            sys.exit("patch-prism: %s: the text to replace is not there once" % rel)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text.replace(old, new))
        print("patch-prism: %s" % rel)

if __name__ == "__main__":
    main()
