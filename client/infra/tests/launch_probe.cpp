// Program testowy uruchamiania (ARCHITECTURE §6.7): `probe <znacznik> [arg...]` uruchamia potomka z tymi
// samymi argumentami i dopisanym `child`, po czym kończy się od razu; potomek po 500 ms zapisuje do pliku
// znacznika argumenty (bez znacznika i `child`). Klient ma czekać na całe drzewo.
#include <windows.h>

#include <fstream>
#include <string>

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        return 2;
    }
    if (std::wstring(argv[argc - 1]) == L"child") {
        Sleep(500);
        std::wofstream out(argv[1]);
        for (int i = 2; i < argc - 1; ++i) {
            out << argv[i] << L'|';
        }
        return 0;
    }
    std::wstring cmd = GetCommandLineW();
    cmd += L" child";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) == 0) {
        return 3;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
