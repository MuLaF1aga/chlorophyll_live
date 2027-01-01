#pragma once
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>

// Emit module-relative stack locations for native check failures without writing process memory.
inline LONG WINAPI reportCheckCrash(EXCEPTION_POINTERS *failure) {
    auto process = GetCurrentProcess();
    auto thread = GetCurrentThread();
    CONTEXT context = *failure->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC = {context.Rip, 0, AddrModeFlat};
    frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
    frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    SymInitialize(process, nullptr, TRUE);
    fprintf(stderr, "Exception %08lx\n", failure->ExceptionRecord->ExceptionCode);
    for (unsigned i = 0; i < 48 && frame.AddrPC.Offset; ++i) {
        IMAGEHLP_MODULE64 module{};
        module.SizeOfStruct = sizeof(module);
        if (SymGetModuleInfo64(process, frame.AddrPC.Offset, &module))
            fprintf(stderr, "%s+0x%llx\n", module.ModuleName, frame.AddrPC.Offset - module.BaseOfImage);
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
            break;
    }
    fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}
