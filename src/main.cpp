#include "battery_reader.h"

#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dbt.h>
#include <strsafe.h>

#include <array>
#include <string>

namespace {

constexpr wchar_t kWindowClass[] = L"GriffinWirelessMainWndClass";
constexpr wchar_t kMutexName[] = L"Local\\GriffinWireless_M602KS_SingleInstance";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"GriffinWireless";
constexpr int kTrayBatteryResourceId = 101;
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kRefreshMessage = WM_APP + 2;
constexpr UINT_PTR kPollTimer = 1;
constexpr UINT kPollIntervalMs = 60'000;

constexpr int IDC_TITLE = 100;
constexpr int IDC_MODEL = 101;
constexpr int IDC_PERCENT = 102;
constexpr int IDC_PROGRESS = 103;
constexpr int IDC_STATUS = 104;
constexpr int IDC_REFRESH = 105;
constexpr int IDC_AUTOSTART = 106;
constexpr int IDC_HINT = 107;

HINSTANCE g_instance = nullptr;
HWND g_window = nullptr;
HWND g_percentLabel = nullptr;
HWND g_progress = nullptr;
HWND g_statusLabel = nullptr;
HWND g_autostartCheck = nullptr;
HFONT g_titleFont = nullptr;
HFONT g_percentFont = nullptr;
HFONT g_normalFont = nullptr;
bool g_trayAdded = false;
HICON g_trayIcon = nullptr;
bool g_hasReading = false;
bool g_staleReading = false;
bool g_lowBatteryNotified = false;
bool g_startHidden = false;
BatteryReading g_lastReading{};
BatteryPercentStabilizer g_percentStabilizer;

std::wstring ModulePath() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                            static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        return {};
    }
    return std::wstring(path.data(), length);
}

bool IsAutostartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }

    std::array<wchar_t, 32768> value{};
    DWORD type = 0;
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    const LONG status = RegQueryValueExW(
        key, kRunValue, nullptr, &type,
        reinterpret_cast<BYTE*>(value.data()), &bytes);
    RegCloseKey(key);

    return status == ERROR_SUCCESS && type == REG_SZ && value[0] != L'\0';
}

bool SetAutostartEnabled(bool enabled) {
    HKEY key = nullptr;
    const LONG openStatus = RegCreateKeyExW(
        HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &key, nullptr);
    if (openStatus != ERROR_SUCCESS) {
        return false;
    }

    LONG status = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring path = ModulePath();
        if (path.empty()) {
            status = ERROR_FILE_NOT_FOUND;
        } else {
            const std::wstring command = L"\"" + path + L"\" --startup";
            status = RegSetValueExW(
                key, kRunValue, 0, REG_SZ,
                reinterpret_cast<const BYTE*>(command.c_str()),
                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        status = RegDeleteValueW(key, kRunValue);
        if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    }

    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

void ApplyFont(HWND control, HFONT font) {
    if (control && font) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

void UpdateTrayTip() {
    if (!g_trayAdded) {
        return;
    }

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = 1;
    data.uFlags = NIF_TIP;

    if (g_hasReading) {
        if (g_staleReading) {
            StringCchPrintfW(data.szTip, ARRAYSIZE(data.szTip),
                L"Griffin Wireless — %u%% (последнее значение)",
                static_cast<unsigned>(g_lastReading.percent));
        } else {
            StringCchPrintfW(data.szTip, ARRAYSIZE(data.szTip),
                L"Griffin Wireless — %u%%",
                static_cast<unsigned>(g_lastReading.percent));
        }
    } else {
        StringCchCopyW(data.szTip, ARRAYSIZE(data.szTip),
                       L"Griffin Wireless — заряд пока неизвестен");
    }

    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void UpdateInterface() {
    if (g_percentLabel) {
        if (g_hasReading) {
            wchar_t text[32]{};
            StringCchPrintfW(text, ARRAYSIZE(text), L"%u%%",
                             static_cast<unsigned>(g_lastReading.percent));
            SetWindowTextW(g_percentLabel, text);
        } else {
            SetWindowTextW(g_percentLabel, L"—");
        }
    }

    if (g_progress) {
        SendMessageW(g_progress, PBM_SETPOS,
            g_hasReading ? g_lastReading.percent : 0, 0);
        const COLORREF color = g_hasReading && g_lastReading.percent <= 20
            ? RGB(210, 65, 65)
            : RGB(35, 155, 90);
        SendMessageW(g_progress, PBM_SETBARCOLOR, 0, color);
    }

    UpdateTrayTip();
}

void SetStatus(const std::wstring& text) {
    if (g_statusLabel) {
        SetWindowTextW(g_statusLabel, text.c_str());
    }
}

void ShowLowBatteryNotification() {
    if (!g_trayAdded || !g_hasReading || g_lastReading.charging) {
        return;
    }
    if (g_lastReading.percent > 20 || g_lowBatteryNotified) {
        return;
    }

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = 1;
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = NIIF_WARNING;
    StringCchCopyW(data.szInfoTitle, ARRAYSIZE(data.szInfoTitle),
                   L"Низкий заряд мыши");
    StringCchPrintfW(data.szInfo, ARRAYSIZE(data.szInfo),
                     L"Redragon Griffin M602-KS: осталось %u%%.",
                     static_cast<unsigned>(g_lastReading.percent));
    Shell_NotifyIconW(NIM_MODIFY, &data);
    g_lowBatteryNotified = true;
}

void PollBattery() {
    const ReadResult result = ReadM602KsBattery();

    if (result.status == ReadStatus::Ok) {
        const bool powerStateChanged = g_hasReading &&
            (g_lastReading.usbConnected != result.reading.usbConnected);
        g_lastReading = result.reading;
        g_lastReading.percent = g_percentStabilizer.Update(
            result.reading.percent, powerStateChanged);
        g_hasReading = true;
        g_staleReading = false;
        SetStatus(result.detail);

        if (g_lastReading.charging || g_lastReading.percent > 25) {
            g_lowBatteryNotified = false;
        }
        ShowLowBatteryNotification();
    } else {
        g_staleReading = g_hasReading;

        switch (result.status) {
        case ReadStatus::NativeSoftwareRunning:
            SetStatus(L"Родное ПО Redragon запущено. Опрос приостановлен для совместимости.");
            break;
        case ReadStatus::NotFound:
            SetStatus(g_hasReading
                ? L"USB-приёмник не найден. Показано последнее известное значение."
                : L"USB-приёмник Redragon M602-KS не найден.");
            break;
        case ReadStatus::AccessDenied:
            SetStatus(L"Нет доступа к приёмнику. Возможно, его использует другая программа.");
            break;
        case ReadStatus::NoResponse:
            SetStatus(g_hasReading
                ? L"Нет корректного ответа. Сохранено последнее значение заряда."
                : L"Приёмник найден, но не вернул корректный процент заряда.");
            break;
        default:
            SetStatus(g_hasReading
                ? L"Ошибка чтения. Сохранено последнее значение заряда."
                : L"Не удалось выполнить чтение уровня заряда.");
            break;
        }
    }

    UpdateInterface();
}

void AddTrayIcon() {
    if (g_trayAdded) {
        return;
    }

    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = g_window;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    const int iconWidth = GetSystemMetrics(SM_CXSMICON);
    const int iconHeight = GetSystemMetrics(SM_CYSMICON);
    g_trayIcon = static_cast<HICON>(LoadImageW(
        g_instance, MAKEINTRESOURCEW(kTrayBatteryResourceId), IMAGE_ICON,
        iconWidth, iconHeight, LR_DEFAULTCOLOR));
    data.hIcon = g_trayIcon ? g_trayIcon : LoadIconW(nullptr, IDI_APPLICATION);
    StringCchCopyW(data.szTip, ARRAYSIZE(data.szTip), L"Griffin Wireless");

    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &data) == TRUE;
    if (g_trayAdded) {
        UpdateTrayTip();
    } else if (g_trayIcon) {
        DestroyIcon(g_trayIcon);
        g_trayIcon = nullptr;
    }
}

void RemoveTrayIcon() {
    if (g_trayAdded) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = g_window;
        data.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &data);
        g_trayAdded = false;
    }

    if (g_trayIcon) {
        DestroyIcon(g_trayIcon);
        g_trayIcon = nullptr;
    }
}

void ShowMainWindow() {
    if (!g_window) {
        return;
    }
    ShowWindow(g_window, SW_SHOW);
    ShowWindow(g_window, SW_RESTORE);
    SetForegroundWindow(g_window);
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    AppendMenuW(menu, MF_STRING, 1, L"Открыть Griffin Wireless");
    AppendMenuW(menu, MF_STRING, 2, L"Обновить заряд");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"Выход");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(g_window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                   point.x, point.y, 0, g_window, nullptr);
    DestroyMenu(menu);
    PostMessageW(g_window, WM_NULL, 0, 0);
}

void CreateControls(HWND window) {
    g_titleFont = CreateFontW(
        -25, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_percentFont = CreateFontW(
        -58, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    g_normalFont = CreateFontW(
        -16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    HWND title = CreateWindowW(L"STATIC", L"Griffin Wireless",
        WS_CHILD | WS_VISIBLE, 24, 18, 390, 38,
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TITLE)), g_instance, nullptr);
    HWND model = CreateWindowW(L"STATIC", L"Redragon Griffin M602-KS",
        WS_CHILD | WS_VISIBLE, 26, 58, 390, 24,
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_MODEL)), g_instance, nullptr);

    g_percentLabel = CreateWindowW(L"STATIC", L"—",
        WS_CHILD | WS_VISIBLE | SS_CENTER,
        24, 88, 410, 78, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PERCENT)), g_instance, nullptr);

    g_progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
        28, 174, 402, 18, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROGRESS)), g_instance, nullptr);
    SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    g_statusLabel = CreateWindowW(L"STATIC",
        L"Ожидание первого ответа от USB-приёмника...",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        28, 205, 402, 48, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)), g_instance, nullptr);

    HWND refresh = CreateWindowW(L"BUTTON", L"Обновить сейчас",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        28, 263, 150, 34, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REFRESH)), g_instance, nullptr);

    g_autostartCheck = CreateWindowW(L"BUTTON",
        L"Автоматический запуск при старте Windows",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        194, 269, 250, 26, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTOSTART)), g_instance, nullptr);

    HWND hint = CreateWindowW(L"STATIC",
        L"Закрытие окна сворачивает приложение в системный трей.",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        28, 306, 410, 22, window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HINT)), g_instance, nullptr);

    ApplyFont(title, g_titleFont);
    ApplyFont(g_percentLabel, g_percentFont);
    ApplyFont(model, g_normalFont);
    ApplyFont(g_statusLabel, g_normalFont);
    ApplyFont(refresh, g_normalFont);
    ApplyFont(g_autostartCheck, g_normalFont);
    ApplyFont(hint, g_normalFont);

    SendMessageW(g_autostartCheck, BM_SETCHECK,
        IsAutostartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
}

LRESULT CALLBACK WindowProc(HWND window, UINT message,
                            WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        g_window = window;
        CreateControls(window);
        AddTrayIcon();
        if (g_startHidden) {
            // Give the Redragon utility time to initialize at Windows sign-in.
            SetTimer(window, kPollTimer, 15'000, nullptr);
        } else {
            SetTimer(window, kPollTimer, kPollIntervalMs, nullptr);
            PostMessageW(window, kRefreshMessage, 0, 0);
        }
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_REFRESH:
            PostMessageW(window, kRefreshMessage, 0, 0);
            return 0;
        case IDC_AUTOSTART: {
            const bool enabled =
                SendMessageW(g_autostartCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!SetAutostartEnabled(enabled)) {
                MessageBoxW(window,
                    L"Не удалось изменить параметр автозапуска.",
                    L"Griffin Wireless", MB_OK | MB_ICONERROR);
                SendMessageW(g_autostartCheck, BM_SETCHECK,
                    enabled ? BST_UNCHECKED : BST_CHECKED, 0);
            }
            return 0;
        }
        case 1:
            ShowMainWindow();
            return 0;
        case 2:
            PostMessageW(window, kRefreshMessage, 0, 0);
            return 0;
        case 3:
            DestroyWindow(window);
            return 0;
        }
        break;

    case kRefreshMessage:
        PollBattery();
        return 0;

    case WM_TIMER:
        if (wParam == kPollTimer) {
            KillTimer(window, kPollTimer);
            SetTimer(window, kPollTimer, kPollIntervalMs, nullptr);
            PollBattery();
        }
        return 0;

    case kTrayMessage:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            ShowMainWindow();
            return 0;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowTrayMenu();
            return 0;
        }
        return 0;

    case WM_CLOSE:
        ShowWindow(window, SW_HIDE);
        return 0;

    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL ||
            wParam == DBT_DEVICEREMOVECOMPLETE ||
            wParam == DBT_DEVNODES_CHANGED) {
            PostMessageW(window, kRefreshMessage, 0, 0);
        }
        return TRUE;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC ||
            wParam == PBT_APMRESUMESUSPEND) {
            PostMessageW(window, kRefreshMessage, 0, 0);
        }
        return TRUE;

    case WM_DESTROY:
        KillTimer(window, kPollTimer);
        RemoveTrayIcon();
        if (g_titleFont) DeleteObject(g_titleFont);
        if (g_percentFont) DeleteObject(g_percentFont);
        if (g_normalFont) DeleteObject(g_normalFont);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    g_instance = instance;

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!mutex) {
        MessageBoxW(nullptr, L"Не удалось создать объект единственного экземпляра.",
                    L"Griffin Wireless", MB_OK | MB_ICONERROR);
        return 1;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kWindowClass, nullptr);
        if (existing) {
            ShowWindow(existing, SW_SHOW);
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&controls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = kWindowClass;
    windowClass.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);

    if (!RegisterClassExW(&windowClass)) {
        MessageBoxW(nullptr, L"Не удалось зарегистрировать окно приложения.",
                    L"Griffin Wireless", MB_OK | MB_ICONERROR);
        CloseHandle(mutex);
        return 1;
    }

    RECT rectangle{0, 0, 470, 348};
    AdjustWindowRect(&rectangle,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);

    const std::wstring commandLine = GetCommandLineW();
    g_startHidden = commandLine.find(L"--startup") != std::wstring::npos;

    HWND window = CreateWindowExW(
        WS_EX_APPWINDOW,
        kWindowClass,
        L"Griffin Wireless",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rectangle.right - rectangle.left,
        rectangle.bottom - rectangle.top,
        nullptr, nullptr, instance, nullptr);

    if (!window) {
        MessageBoxW(nullptr, L"Не удалось создать главное окно.",
                    L"Griffin Wireless", MB_OK | MB_ICONERROR);
        CloseHandle(mutex);
        return 1;
    }

    if (!g_startHidden) {
        ShowWindow(window, showCommand == SW_HIDE ? SW_SHOWNORMAL : showCommand);
        UpdateWindow(window);
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    CloseHandle(mutex);
    return static_cast<int>(message.wParam);
}
