#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>

namespace {

const wchar_t* kWindowClass = L"BGPauseDummyWindowClass";

struct WindowState {
    std::atomic<bool>* stop = nullptr;
};

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }

    WindowState* state = reinterpret_cast<WindowState*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (message == WM_DESTROY) {
        if (state != nullptr && state->stop != nullptr) state->stop->store(true);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool RegisterDummyClass(HINSTANCE instance) {
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &WindowProc;
    wc.lpszClassName = kWindowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassExW(&wc) != 0) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool ParseInt(const wchar_t* text, int& value) {
    if (text == nullptr || *text == L'\0') return false;
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(text, &end, 10);
    if (end == text || *end != L'\0' || parsed < 0 || parsed > 4096) return false;
    value = static_cast<int>(parsed);
    return true;
}

std::wstring QuoteArg(const std::wstring& value) {
    std::wstring quoted = L"\"";
    size_t backslashes = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        const wchar_t ch = value[i];
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'\"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted += L'\"';
            backslashes = 0;
        } else {
            quoted.append(backslashes, L'\\');
            quoted += ch;
            backslashes = 0;
        }
    }
    quoted.append(backslashes * 2, L'\\');
    quoted += L'\"';
    return quoted;
}

bool StartDetachedChild(int argc, LPWSTR* argv, DWORD& childPid) {
    childPid = 0;
    wchar_t buffer[32768] = {};
    const DWORD length = GetModuleFileNameW(nullptr, buffer,
                                            static_cast<DWORD>(sizeof(buffer) /
                                                               sizeof(buffer[0])));
    if (length == 0 || length >= sizeof(buffer) / sizeof(buffer[0]) || argc < 3) {
        return false;
    }

    const std::wstring executable(buffer, length);
    std::wstring command = QuoteArg(executable);
    for (int i = 2; i < argc; ++i) {
        command += L" ";
        command += QuoteArg(argv[i]);
    }

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    DWORD creationFlags = CREATE_NEW_PROCESS_GROUP;
    if (argc == 3 && _wcsicmp(argv[2], L"--stub") == 0) {
        // ponytail: keep the test stub pre-worker; use a dedicated one-thread helper if this
        // host's process instrumentation ever changes the suspended shape.
        creationFlags |= CREATE_SUSPENDED;
    }
    if (!CreateProcessW(executable.c_str(), &command[0], nullptr, nullptr, FALSE,
                        creationFlags, nullptr, nullptr, &startup, &process)) {
        return false;
    }
    childPid = process.dwProcessId;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return childPid != 0;
}

void WorkerLoop(std::atomic<bool>* stop) {
    LARGE_INTEGER frequency = {};
    QueryPerformanceFrequency(&frequency);
    const LONGLONG spinTicks = frequency.QuadPart / 250;
    while (!stop->load()) {
        LARGE_INTEGER start = {};
        QueryPerformanceCounter(&start);
        volatile unsigned long spin = 0;
        while (!stop->load()) {
            LARGE_INTEGER now = {};
            QueryPerformanceCounter(&now);
            ++spin;
            if (now.QuadPart - start.QuadPart >= spinTicks) break;
        }
        Sleep(4);
    }
}

// A large game's window thread is busy for a while after the process is woken, before it takes
// messages again. A gap in this loop means the process was suspended; the thread then stays away
// from its messages for `wakeBusyMs` of AWAKE time (a later suspension does not count).
void PumpSlowAfterWake(int wakeBusyMs) {
    MSG message = {};
    ULONGLONG last = GetTickCount64();
    for (;;) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        if (GetTickCount64() - last > 400) {
            ULONGLONG awake = 0;
            for (ULONGLONG before = GetTickCount64(); awake < static_cast<ULONGLONG>(wakeBusyMs);) {
                Sleep(10);
                const ULONGLONG now = GetTickCount64();
                awake += now - before < 100 ? now - before : 0;
                before = now;
            }
        }
        last = GetTickCount64();
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}

int RunWindow(HINSTANCE instance, const wchar_t* mode, int workerCount, int megabytes,
              int showCommand, int wakeBusyMs = 0) {
    if (!RegisterDummyClass(instance)) return 3;

    SIZE_T bytes = 0;
    void* allocation = nullptr;
    if (megabytes > 0) {
        bytes = static_cast<SIZE_T>(megabytes) * 1024u * 1024u;
        allocation = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (allocation == nullptr) return 4;
        volatile unsigned char* pages = static_cast<volatile unsigned char*>(allocation);
        for (SIZE_T offset = 0; offset < bytes; offset += 4096u) {
            pages[offset] = static_cast<unsigned char>(offset & 0xffu);
        }
        if (bytes != 0) pages[bytes - 1] = 0;
    }

    std::atomic<bool> stop(false);
    std::vector<std::thread> workers;
    try {
        for (int i = 0; i < workerCount; ++i) {
            workers.push_back(std::thread(&WorkerLoop, &stop));
        }
    } catch (...) {
        stop.store(true);
        for (size_t i = 0; i < workers.size(); ++i) workers[i].join();
        if (allocation != nullptr) VirtualFree(allocation, 0, MEM_RELEASE);
        return 5;
    }

    const DWORD pid = GetCurrentProcessId();
    const std::wstring title = std::wstring(L"BGPause dummy ") + mode + L" " +
                               std::to_wstring(pid);
    WindowState state;
    state.stop = &stop;
    HWND hwnd = CreateWindowExW(0, kWindowClass, title.c_str(), WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, 900, 600, nullptr, nullptr,
                                instance, &state);
    if (hwnd == nullptr) {
        stop.store(true);
        for (size_t i = 0; i < workers.size(); ++i) workers[i].join();
        if (allocation != nullptr) VirtualFree(allocation, 0, MEM_RELEASE);
        return 6;
    }

    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);

    if (wakeBusyMs > 0) PumpSlowAfterWake(wakeBusyMs);
    MSG message = {};
    while (wakeBusyMs == 0) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) break;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    stop.store(true);
    for (size_t i = 0; i < workers.size(); ++i) workers[i].join();
    if (allocation != nullptr) VirtualFree(allocation, 0, MEM_RELEASE);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr || argc < 2) {
        if (argv != nullptr) LocalFree(argv);
        return 2;
    }

    int result = 2;
    if (_wcsicmp(argv[1], L"--detach") == 0) {
        DWORD childPid = 0;
        result = StartDetachedChild(argc, argv, childPid) ? static_cast<int>(childPid) : 0;
    } else if (_wcsicmp(argv[1], L"--stub") == 0 && argc == 2) {
        Sleep(INFINITE);
        result = 0;
    } else if (_wcsicmp(argv[1], L"--front") == 0 && argc == 2) {
        result = RunWindow(instance, L"front", 0, 0, showCommand);
    } else if (_wcsicmp(argv[1], L"--game") == 0 && (argc == 4 || argc == 5)) {
        int workerCount = 0;
        int megabytes = 0;
        int wakeBusyMs = 0;
        if (ParseInt(argv[2], workerCount) && ParseInt(argv[3], megabytes) &&
            (argc == 4 || (ParseInt(argv[4], wakeBusyMs) && wakeBusyMs >= 0)) &&
            workerCount <= 128 && megabytes <= 4096 && megabytes > 0) {
            result = RunWindow(instance, L"game", workerCount, megabytes, showCommand, wakeBusyMs);
        }
    }

    LocalFree(argv);
    return result;
}
