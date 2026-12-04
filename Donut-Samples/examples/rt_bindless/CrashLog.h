#pragma once

#ifdef _WIN32

#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#include <string>
#include <vector>

namespace crashlog
{
    inline std::vector<std::string>& Breadcrumbs()
    {
        static std::vector<std::string> b;
        return b;
    }

    inline void Crumb(const std::string& s)
    {
        auto& b = Breadcrumbs();
        b.push_back(s);
        if (b.size() > 96)
            b.erase(b.begin());
    }

    inline std::string LogPath()
    {
        char buf[MAX_PATH];
        GetModuleFileNameA(nullptr, buf, MAX_PATH);
        std::string p(buf);
        const size_t pos = p.find_last_of("\\/");
        return (pos == std::string::npos ? std::string(".") : p.substr(0, pos)) + "\\editor_crash.log";
    }

    inline LONG WINAPI Filter(EXCEPTION_POINTERS* ep)
    {
        FILE* f = nullptr;
        fopen_s(&f, LogPath().c_str(), "w");
        if (!f)
            return EXCEPTION_EXECUTE_HANDLER;

        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "=== EDITOR CRASH %04d-%02d-%02d %02d:%02d:%02d ===\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        fprintf(f, "ExceptionCode: 0x%08X\n", ep->ExceptionRecord->ExceptionCode);
        fprintf(f, "ExceptionAddress: %p\n", ep->ExceptionRecord->ExceptionAddress);
        if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
            ep->ExceptionRecord->NumberParameters >= 2)
        {
            fprintf(f, "AccessViolation: %s address %p\n",
                ep->ExceptionRecord->ExceptionInformation[0] == 1 ? "write" :
                ep->ExceptionRecord->ExceptionInformation[0] == 0 ? "read" : "exec",
                (void*)ep->ExceptionRecord->ExceptionInformation[1]);
        }

        fprintf(f, "\n--- Breadcrumbs (last actions) ---\n");
        for (const auto& s : Breadcrumbs())
            fprintf(f, "  %s\n", s.c_str());

        fprintf(f, "\n--- Stack trace ---\n");
        HANDLE proc = GetCurrentProcess();
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(proc, nullptr, TRUE);
        void* stack[96];
        const USHORT n = CaptureStackBackTrace(0, 96, stack, nullptr);
        SYMBOL_INFO* sym = (SYMBOL_INFO*)calloc(sizeof(SYMBOL_INFO) + 512, 1);
        if (sym)
        {
            sym->MaxNameLen = 511;
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            IMAGEHLP_LINE64 line;
            line.SizeOfStruct = sizeof(line);
            for (USHORT i = 0; i < n; i++)
            {
                const DWORD64 addr = (DWORD64)stack[i];
                DWORD disp = 0;
                if (SymFromAddr(proc, addr, nullptr, sym))
                {
                    if (SymGetLineFromAddr64(proc, addr, &disp, &line))
                        fprintf(f, "  %s (%s:%lu)\n", sym->Name, line.FileName, line.LineNumber);
                    else
                        fprintf(f, "  %s\n", sym->Name);
                }
                else
                {
                    fprintf(f, "  %p\n", (void*)addr);
                }
            }
            free(sym);
        }
        SymCleanup(proc);
        fclose(f);
        return EXCEPTION_EXECUTE_HANDLER;
    }

    inline void Install()
    {
        SetUnhandledExceptionFilter(Filter);
    }
}

#else

#include <string>
#include <vector>

namespace crashlog
{
    inline std::vector<std::string>& Breadcrumbs()
    {
        static std::vector<std::string> b;
        return b;
    }

    inline void Crumb(const std::string& s)
    {
        auto& b = Breadcrumbs();
        b.push_back(s);
        if (b.size() > 96)
            b.erase(b.begin());
    }

    inline void Install()
    {
    }
}

#endif