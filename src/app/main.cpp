// Point d'entree : fenetre Win32 + Direct3D 11 + Dear ImGui / ImPlot.
// Rendu synchronise sur l'ecran (VSync => 60/120/144 Hz selon le moniteur),
// pause quasi totale quand la fenetre est masquee ou reduite.

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <memory>

#include "app/app.h"
#include "app/theme.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "implot.h"
#include "output/process_util.h"
#include "runtime/log.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
bool g_occluded = false;
UINT g_resizeW = 0, g_resizeH = 0;
float g_dpiScale = 1.f;
et::ui::App* g_app = nullptr;
constexpr int kHotkeyBypass = 1;  // Ctrl+Alt+B

void CreateRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

void CleanupRenderTarget() {
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)  // pas de GPU compatible : rendu logiciel WARP
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                           &sd, &g_swapChain, &g_device, &got, &g_context);
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_swapChain) g_swapChain->Release();
    if (g_context) g_context->Release();
    if (g_device) g_device->Release();
    g_swapChain = nullptr;
    g_context = nullptr;
    g_device = nullptr;
}

// Barre de titre Windows assortie au theme : mode sombre (Windows 10 2004+ / 11) et, sous Windows 11,
// couleur de fond et de texte de la barre. Sans effet (et sans erreur) sur les versions qui l'ignorent.
void ApplyTitleBar(HWND hwnd) {
    const BOOL dark = et::ui::pal::IsLight ? FALSE : TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));  // anciennes versions de Windows 10
    auto bgr = [](uint32_t rgb) -> COLORREF { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); };
    const COLORREF cap = bgr(et::ui::pal::Side), txt = bgr(et::ui::pal::Text);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &txt, sizeof(txt));
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    // Windows 10 ne repeint la barre de titre qu'a la prochaine (des)activation : on la provoque.
    const BOOL active = GetActiveWindow() == hwnd;
    SendMessageW(hwnd, WM_NCACTIVATE, !active, 0);
    SendMessageW(hwnd, WM_NCACTIVATE, active, 0);
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return TRUE;
    switch (msg) {
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            g_resizeW = LOWORD(lParam);
            g_resizeH = HIWORD(lParam);
            return 0;
        case WM_GETMINMAXINFO: {
            // Taille minimale 1280x720 (zone client), mise a l'echelle DPI.
            RECT r{0, 0, static_cast<LONG>(1280 * g_dpiScale), static_cast<LONG>(720 * g_dpiScale)};
            AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
            return 0;
        }
        case WM_DPICHANGED: {
            // Nouvel ecran ou nouvelle echelle Windows : polices et style reconstruits a la bonne taille
            // (sinon texte flou ou mal dimensionne).
            g_dpiScale = LOWORD(wParam) / 96.f;
            if (g_app) g_app->SetDpi(g_dpiScale);
            const RECT* r = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(hWnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE:
            // Theme « Systeme » : suit le passage clair / sombre de Windows.
            if (lParam && g_app && !lstrcmpW(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet"))
                g_app->OnSystemThemeChanged();
            break;
        case WM_HOTKEY:
            if (wParam == kHotkeyBypass && g_app) g_app->EmergencyBypass();
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;  // pas de menu ALT
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdLine, int) {
    // Instance unique : deux EliteTune se disputeraient HidHide et la manette virtuelle.
    // Apres une relance en administrateur, on attend que l'ancienne instance se ferme.
    const bool relaunched = cmdLine && wcsstr(cmdLine, L"--relaunched") != nullptr;
    HANDLE instanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\EliteTune.SingleInstance");
    const DWORD w = instanceMutex ? WaitForSingleObject(instanceMutex, relaunched ? 10000 : 0) : WAIT_FAILED;
    if (w == WAIT_TIMEOUT) {
        MessageBoxW(nullptr, L"EliteTune est déjà ouvert.", L"EliteTune", MB_ICONINFORMATION);
        return 0;
    }

    ImGui_ImplWin32_EnableDpiAwareness();

    HICON icon = LoadIconW(hInst, MAKEINTRESOURCEW(1));  // assets/elitetune.ico, via elitetune.rc
    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, WndProc, 0, 0, hInst, icon, LoadCursor(nullptr, IDC_ARROW),
                   nullptr, nullptr, L"EliteTuneWnd", icon};
    RegisterClassExW(&wc);

    const POINT origin{0, 0};
    g_dpiScale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY));
    RECT r{0, 0, static_cast<LONG>(1500 * g_dpiScale), static_cast<LONG>(920 * g_dpiScale)};
    AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
    // Taille ramenee a 94 % de la zone de travail (barre des taches exclue) et fenetre centree :
    // jamais de bas de fenetre cache sous la barre des taches sur un ecran 1080p.
    int winW = r.right - r.left, winH = r.bottom - r.top, winX = CW_USEDEFAULT, winY = CW_USEDEFAULT;
    {
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            const RECT& wa = mi.rcWork;
            const int aw = wa.right - wa.left, ah = wa.bottom - wa.top;
            winW = std::min(winW, aw * 94 / 100);
            winH = std::min(winH, ah * 94 / 100);
            winX = wa.left + (aw - winW) / 2;
            winY = wa.top + (ah - winH) / 2;
        }
    }
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"EliteTune — Elite Series 2", WS_OVERLAPPEDWINDOW, winX, winY,
                                winW, winH, nullptr, nullptr, hInst, nullptr);
    if (!hwnd || !CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, hInst);
        MessageBoxW(nullptr, L"Impossible d'initialiser Direct3D 11.", L"EliteTune", MB_ICONERROR);
        return 1;
    }
    g_dpiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // pas de imgui.ini : mise en page fixe
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Navigation a la manette volontairement desactivee : la manette est l'objet mesure.

    et::ui::SetTheme(et::ui::ThemeId::Dark);  // theme de la session applique avant la premiere image
    et::ui::LoadFonts(g_dpiScale);
    et::ui::ApplyStyle(g_dpiScale);
    ApplyTitleBar(hwnd);
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);

    {
        auto app = std::make_unique<et::ui::App>(g_dpiScale);
        g_app = app.get();
        const bool hotkey = RegisterHotKey(hwnd, kHotkeyBypass, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'B') != FALSE;
        if (!hotkey) et::Log::Get().Warn("Raccourci Ctrl+Alt+B indisponible (deja utilise par une autre application).");

        bool done = false;
        std::filesystem::path updateInstaller;  // installeur a lancer apres fermeture complete
        while (!done) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.message == WM_QUIT) done = true;
            }
            if (done) break;

            // Fenetre masquee / reduite : on ne rend plus (CPU ~0).
            if (g_occluded && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
                Sleep(16);
                continue;
            }
            g_occluded = false;

            if (g_resizeW != 0 && g_resizeH != 0) {
                CleanupRenderTarget();
                g_swapChain->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
                g_resizeW = g_resizeH = 0;
                CreateRenderTarget();
            }

            // Theme ou echelle modifies (reglages, changement d'ecran) : polices et style reconstruits
            // entre deux images ; la texture des polices est recreee par ImGui_ImplDX11_NewFrame.
            {
                et::ui::ThemeId th;
                float sc;
                if (app->TakeVisualChange(th, sc)) {
                    et::ui::SetTheme(th);
                    et::ui::LoadFonts(sc);
                    ImGui_ImplDX11_InvalidateDeviceObjects();
                    et::ui::ApplyStyle(sc);
                    app->SetScale(sc);
                    ApplyTitleBar(hwnd);
                }
            }
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();
            app->Frame();
            ImGui::Render();

            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            const ImVec4 bg = et::ui::HexV4(et::ui::pal::Bg);
            const float clear[4] = {bg.x, bg.y, bg.z, 1.f};
            g_context->ClearRenderTargetView(g_rtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

            const HRESULT hr = g_swapChain->Present(1, 0);  // VSync
            g_occluded = (hr == DXGI_STATUS_OCCLUDED);

            if (!app->PendingInstaller().empty()) {
                updateInstaller = app->PendingInstaller();
                done = true;
            }
            if (app->WantsRelaunchElevated()) {
                app->ClearRelaunchRequest();
                wchar_t exe[MAX_PATH] = {};
                GetModuleFileNameW(nullptr, exe, MAX_PATH);
                SHELLEXECUTEINFOW sei{sizeof(sei)};
                sei.lpVerb = L"runas";
                sei.lpFile = exe;
                sei.lpParameters = L"--relaunched";
                sei.nShow = SW_SHOWNORMAL;
                if (ShellExecuteExW(&sei))
                    done = true;  // la nouvelle instance attend notre fermeture
                else
                    et::Log::Get().Warn("Relance en administrateur annulee.");
            }
        }
        UnregisterHotKey(hwnd, kHotkeyBypass);
        g_app = nullptr;
        app.reset();  // HidHide restaure, sortie retiree, session sauvegardee, thread temps reel arrete

        // Mise a jour : l'installeur est lance seulement maintenant, EliteTune etant ferme. On libere le
        // verrou d'instance unique pour que l'installeur (AppMutex) ne croie pas l'application ouverte.
        if (!updateInstaller.empty()) {
            ShowWindow(hwnd, SW_HIDE);
            if (instanceMutex) {
                ReleaseMutex(instanceMutex);
                CloseHandle(instanceMutex);
                instanceMutex = nullptr;
            }
            std::string err;
            if (!et::Updater::RunInstaller(updateInstaller, err)) {
                const std::wstring msg = L"La mise à jour n'a pas pu être lancée : " + et::FromUtf8(err) +
                                         L"\nRelancez EliteTune ; l'installeur reste dans\n" +
                                         updateInstaller.parent_path().wstring();
                MessageBoxW(nullptr, msg.c_str(), L"EliteTune", MB_ICONWARNING);
            }
        }
    }

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, hInst);
    return 0;
}
