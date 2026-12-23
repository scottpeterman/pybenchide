// tests/crashtrace.h
//
// Windows only: when the test binary crashes, print the case that was running
// and a stack trace to stderr. ctest reports a crash as "SegFault" and nothing
// else, and a runner keeps no dump, so without this a crash that happens one
// run in ten says nothing about where it was. The process still ends with the
// exception's code, so ctest still reports the crash.
//
// Function names and lines need the .pdb beside the .exe (CMakeLists.txt
// builds the tests with one under MSVC). Without it, module+offset is printed.
#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h, which it needs.
#include <dbghelp.h>

#include <cstdio>
#include <cstring>

#include "harness.h"

namespace crashtrace {

inline DWORD &mainThread() {
    static DWORD id = 0;
    return id;
}

inline LONG WINAPI onCrash(EXCEPTION_POINTERS *info) {
    static LONG entered = 0;
    if (InterlockedExchange(&entered, 1)) return EXCEPTION_EXECUTE_HANDLER;

    const EXCEPTION_RECORD *rec = info->ExceptionRecord;
    std::fprintf(stderr, "  CRASH in case: %s\n", harness::currentCase().c_str());
    std::fprintf(stderr, "  exception 0x%08lx at %p, on %s thread\n", rec->ExceptionCode,
                 rec->ExceptionAddress,
                 GetCurrentThreadId() == mainThread() ? "the main" : "another");
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        const ULONG_PTR kind = rec->ExceptionInformation[0];
        std::fprintf(stderr, "  %s address %p\n",
                     kind == 0 ? "reading" : kind == 1 ? "writing" : "executing",
                     reinterpret_cast<void *>(rec->ExceptionInformation[1]));
    }

    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);

    CONTEXT ctx = *info->ContextRecord;  // StackWalk64 changes it
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 64; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &ctx,
                         nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        // A return address is the instruction after the call; one byte back
        // is inside it, so the line is the call's own.
        const DWORD64 pc = i == 0 ? frame.AddrPC.Offset : frame.AddrPC.Offset - 1;

        char path[MAX_PATH] = "?";
        const DWORD64 base = SymGetModuleBase64(process, pc);
        if (base) GetModuleFileNameA(reinterpret_cast<HMODULE>(base), path, MAX_PATH);
        const char *slash = std::strrchr(path, '\\');
        const char *module = slash ? slash + 1 : path;

        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
        auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 offset = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        if (!SymFromAddr(process, pc, &offset, symbol))
            std::fprintf(stderr, "  #%02d %s+0x%llx\n", i, module,
                         static_cast<unsigned long long>(pc - base));
        else if (SymGetLineFromAddr64(process, pc, &column, &line))
            std::fprintf(stderr, "  #%02d %s!%s  %s:%lu\n", i, module, symbol->Name,
                         line.FileName, line.LineNumber);
        else
            std::fprintf(stderr, "  #%02d %s!%s+0x%llx\n", i, module, symbol->Name,
                         static_cast<unsigned long long>(offset));
        std::fflush(stderr);
    }
    std::fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;  // end the process with the exception's code
}

inline void install() {
    mainThread() = GetCurrentThreadId();
    // No "has stopped working" box: on a runner nobody closes it.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(onCrash);
}

}  // namespace crashtrace

#else

namespace crashtrace {
inline void install() {}
}  // namespace crashtrace

#endif
