#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "PluginInterface.h"
#include "resource.h"

#pragma comment(lib, "Shlwapi.lib")
#pragma comment(lib, "Comdlg32.lib")
#pragma comment(lib, "Comctl32.lib")

extern HMODULE g_hModule;

namespace detail {

constexpr UINT_PTR kDebounceTimerId = 1;
constexpr UINT WM_TOK_RESULT = WM_APP + 1;
constexpr size_t kMaxDocBytes = 48 * 1024 * 1024;

HWND g_hiddenHwnd = nullptr;
NppData g_nppData{};
std::wstring g_pythonPath;
std::wstring g_model;
std::wstring g_scriptPath;
std::wstring g_iniPath;
std::atomic<std::uint64_t> g_generation{0};
bool g_highlightTokens = false;

void initPaths()
{
    wchar_t dllPath[MAX_PATH];
    GetModuleFileNameW(g_hModule, dllPath, MAX_PATH);
    std::wstring base(dllPath);
    const auto slash = base.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        base.resize(slash);
    g_scriptPath = base + L"\\python\\tiktoken_count.py";

    wchar_t cfgDir[MAX_PATH] = {};
    const int n = static_cast<int>(SendMessageW(
        g_nppData._nppHandle, NPPM_GETPLUGINSCONFIGDIR, MAX_PATH, reinterpret_cast<LPARAM>(cfgDir)));
    if (n > 0 && n < MAX_PATH)
        g_iniPath.assign(cfgDir) += L"\\NppTikToken.ini";
    else
        g_iniPath = base + L"\\NppTikToken.ini";
}

void loadSettings()
{
    wchar_t py[MAX_PATH * 2] = {};
    wchar_t model[256] = {};
    GetPrivateProfileStringW(L"Settings", L"PythonPath", L"", py, static_cast<DWORD>(std::size(py)), g_iniPath.c_str());
    GetPrivateProfileStringW(L"Settings", L"Model", L"gpt-4o", model, static_cast<DWORD>(std::size(model)), g_iniPath.c_str());
    g_pythonPath = py;
    g_model = model;
    g_highlightTokens = GetPrivateProfileIntW(L"Settings", L"HighlightTokens", 0, g_iniPath.c_str()) != 0;
}

void saveSettings()
{
    WritePrivateProfileStringW(L"Settings", L"PythonPath", g_pythonPath.c_str(), g_iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"Model", g_model.c_str(), g_iniPath.c_str());
    WritePrivateProfileStringW(L"Settings", L"HighlightTokens", g_highlightTokens ? L"1" : L"0", g_iniPath.c_str());
}

HWND getCurrentScintilla()
{
    int which = 0;
    SendMessageW(g_nppData._nppHandle, NPPM_GETCURRENTSCINTILLA, 0, reinterpret_cast<LPARAM>(&which));
    return (which == 0) ? g_nppData._scintillaMainHandle : g_nppData._scintillaSecondHandle;
}

struct TiktokenInput {
    std::vector<char> utf8;
    bool fromSelection = false;
    intptr_t anchorBytes = 0;
};

TiktokenInput captureUtf8ForTiktoken()
{
    TiktokenInput out;
    HWND sci = getCurrentScintilla();
    const LRESULT selEmpty = SendMessageW(sci, SCI_GETSELECTIONEMPTY, 0, 0);
    if (selEmpty) {
        const LRESULT len = SendMessageW(sci, SCI_GETLENGTH, 0, 0);
        if (len <= 0)
            return out;
        std::vector<char> buf(static_cast<size_t>(len) + 1);
        SendMessageW(sci, SCI_GETTEXT, static_cast<WPARAM>(buf.size()), reinterpret_cast<LPARAM>(buf.data()));
        buf.pop_back();
        out.utf8 = std::move(buf);
        out.fromSelection = false;
        out.anchorBytes = 0;
        return out;
    }
    LRESULT a = SendMessageW(sci, SCI_GETSELECTIONSTART, 0, 0);
    LRESULT b = SendMessageW(sci, SCI_GETSELECTIONEND, 0, 0);
    if (b < a)
        std::swap(a, b);
    const size_t span = static_cast<size_t>(b - a);
    if (span == 0) {
        out.fromSelection = true;
        out.anchorBytes = a;
        return out;
    }
    std::vector<char> buf(span + 1);
    const LRESULT got = SendMessageW(sci, SCI_GETSELTEXT, 0, reinterpret_cast<LPARAM>(buf.data()));
    if (got < 0) {
        out.fromSelection = true;
        out.anchorBytes = a;
        return out;
    }
    buf.resize(static_cast<size_t>(got));
    out.utf8 = std::move(buf);
    out.fromSelection = true;
    out.anchorBytes = a;
    return out;
}

std::wstring sanitizeModel(std::wstring m)
{
    m.erase(std::remove(m.begin(), m.end(), L'"'), m.end());
    return m;
}

std::wstring trimFractionalZeros(std::wstring s)
{
    if (s.find(L'.') == std::wstring::npos)
        return s;
    while (!s.empty() && s.back() == L'0')
        s.pop_back();
    if (!s.empty() && s.back() == L'.')
        s.pop_back();
    return s;
}

std::wstring formatWithCommas(uint64_t n)
{
    if (n == 0)
        return L"0";
    std::wstring rev;
    int digitCount = 0;
    while (n > 0) {
        if (digitCount > 0 && digitCount % 3 == 0)
            rev.push_back(L',');
        rev.push_back(static_cast<wchar_t>(L'0' + (n % 10)));
        n /= 10;
        ++digitCount;
    }
    return std::wstring(rev.rbegin(), rev.rend());
}

std::wstring formatCompactSuffix(double value, wchar_t suffix)
{
    wchar_t tmp[32];
    swprintf_s(tmp, L"%.2f", value);
    return trimFractionalZeros(std::wstring(tmp)) + suffix;
}

std::wstring formatTokenNumber(long long n)
{
    if (n <= 0)
        return L"0";
    const auto u = static_cast<uint64_t>(n);
    if (u < 1000)
        return formatWithCommas(u);
    if (u < 100000ULL)
        return formatWithCommas(u);
    if (u < 1000000ULL)
        return formatCompactSuffix(static_cast<double>(u) / 1000.0, L'K');
    if (u < 1000000000ULL)
        return formatCompactSuffix(static_cast<double>(u) / 1000000.0, L'M');
    return formatCompactSuffix(static_cast<double>(u) / 1000000000.0, L'B');
}

void stripTrailingCrlf(std::string& s)
{
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
        s.pop_back();
}

bool runTiktokenSubprocess(const std::vector<char>& utf8, const std::wstring& pythonExe, const std::wstring& scriptPath,
    const std::wstring& model, bool withSpans, std::string& accumulated)
{
    accumulated.clear();
    if (pythonExe.empty() || !PathFileExistsW(pythonExe.c_str()))
        return false;
    if (!PathFileExistsW(scriptPath.c_str()))
        return false;

    HANDLE outRd = nullptr, outWr = nullptr;
    HANDLE inRd = nullptr, inWr = nullptr;
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    if (!CreatePipe(&outRd, &outWr, &sa, 0))
        return false;
    if (!CreatePipe(&inRd, &inWr, &sa, 0)) {
        CloseHandle(outRd);
        CloseHandle(outWr);
        return false;
    }
    SetHandleInformation(outRd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWr, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWr;
    si.hStdError = outWr;
    si.hStdInput = inRd;

    std::wstring cmd = L'"' + pythonExe + L"\" \"" + scriptPath + L"\" --model \"" + model + L'"';
    if (withSpans)
        cmd += L" --spans";
    std::vector<wchar_t> cmdMut(cmd.begin(), cmd.end());
    cmdMut.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    const BOOL created = CreateProcessW(nullptr, cmdMut.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(outWr);
    CloseHandle(inRd);
    if (!created) {
        CloseHandle(outRd);
        CloseHandle(inWr);
        return false;
    }

    size_t off = 0;
    while (off < utf8.size()) {
        DWORD wn = 0;
        const DWORD chunk = static_cast<DWORD>(std::min(utf8.size() - off, size_t{65536}));
        if (!WriteFile(inWr, utf8.data() + off, chunk, &wn, nullptr) || wn == 0)
            break;
        off += wn;
    }
    CloseHandle(inWr);

    char readBuf[4096];
    for (;;) {
        DWORD nread = 0;
        if (!ReadFile(outRd, readBuf, sizeof(readBuf), &nread, nullptr) || nread == 0)
            break;
        accumulated.append(readBuf, nread);
    }
    CloseHandle(outRd);
    WaitForSingleObject(pi.hProcess, 60000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    stripTrailingCrlf(accumulated);
    return true;
}

std::optional<long long> parseCountOnlyOutput(std::string acc)
{
    stripTrailingCrlf(acc);
    if (acc == "ERR_IMPORT" || acc == "ERR_MODEL" || acc == "ERR_ENCODE")
        return std::nullopt;
    long long value = 0;
    const char* first = acc.data();
    const char* last = first + acc.size();
    const auto r = std::from_chars(first, last, value);
    if (r.ec != std::errc{} || r.ptr != last)
        return std::nullopt;
    return value;
}

bool parseCommaSpanPairs(const std::string& line, std::vector<std::pair<int, int>>* spans)
{
    spans->clear();
    const char* p = line.c_str();
    while (*p == ' ' || *p == '\t' || *p == '\r')
        ++p;
    if (*p == 0)
        return true;
    for (;;) {
        char* ep = nullptr;
        const long a = std::strtol(p, &ep, 10);
        if (ep == p)
            return false;
        p = ep;
        if (*p != ',')
            return false;
        ++p;
        const long b = std::strtol(p, &ep, 10);
        if (ep == p)
            return false;
        p = ep;
        if (a < 0 || b < a || b > INT_MAX)
            return false;
        spans->push_back({static_cast<int>(a), static_cast<int>(b)});
        if (*p == 0)
            return true;
        if (*p == ',')
            ++p;
        else if (*p == ' ' || *p == '\t' || *p == '\r') {
            while (*p == ' ' || *p == '\t' || *p == '\r')
                ++p;
        } else
            return false;
    }
}

struct TiktokenAnalysis {
    std::optional<long long> count;
    std::vector<std::pair<int, int>> spans;
    bool spansLineOk = false;
};

TiktokenAnalysis runTiktokenAnalysis(const std::vector<char>& utf8, const std::wstring& pythonExe, const std::wstring& scriptPath,
    const std::wstring& model, bool withSpans)
{
    TiktokenAnalysis out;
    std::string acc;
    if (!runTiktokenSubprocess(utf8, pythonExe, scriptPath, model, withSpans, acc))
        return out;

    if (!withSpans) {
        out.count = parseCountOnlyOutput(std::move(acc));
        return out;
    }

    const size_t nl = acc.find('\n');
    if (nl == std::string::npos) {
        out.count = parseCountOnlyOutput(acc);
        return out;
    }
    std::string line1 = acc.substr(0, nl);
    std::string line2 = acc.substr(nl + 1);
    stripTrailingCrlf(line1);
    stripTrailingCrlf(line2);
    out.count = parseCountOnlyOutput(std::move(line1));
    out.spansLineOk = parseCommaSpanPairs(line2, &out.spans);
    return out;
}

constexpr int kTokenIndicatorFirst = 26;
constexpr int kTokenIndicatorCount = 6;

void setupTokenIndicators(HWND sci)
{
    if (!sci)
        return;
    static const COLORREF kPastels[] = {
        RGB(232, 208, 255), RGB(200, 240, 210), RGB(255, 224, 196), RGB(200, 228, 255), RGB(255, 248, 200), RGB(228, 220, 255)};
    for (int i = 0; i < kTokenIndicatorCount; ++i) {
        const int id = kTokenIndicatorFirst + i;
        SendMessageW(sci, SCI_INDICSETSTYLE, id, INDIC_STRAIGHTBOX);
        SendMessageW(sci, SCI_INDICSETFORE, id, static_cast<LPARAM>(kPastels[i]));
        SendMessageW(sci, SCI_INDICSETUNDER, id, 1);
        SendMessageW(sci, SCI_INDICSETALPHA, id, 120);
        SendMessageW(sci, SCI_INDICSETOUTLINEALPHA, id, 0);
    }
}

void clearTokenIndicators(HWND sci)
{
    if (!sci)
        return;
    const LRESULT len = SendMessageW(sci, SCI_GETLENGTH, 0, 0);
    if (len <= 0)
        return;
    for (int i = 0; i < kTokenIndicatorCount; ++i) {
        SendMessageW(sci, SCI_SETINDICATORCURRENT, kTokenIndicatorFirst + i, 0);
        SendMessageW(sci, SCI_INDICATORCLEARRANGE, 0, static_cast<LPARAM>(len));
    }
}

void applyTokenSpanHighlights(HWND sci, const std::vector<std::pair<int, int>>& spans, intptr_t anchorBytes)
{
    if (!sci)
        return;
    setupTokenIndicators(sci);
    const LRESULT docLen = SendMessageW(sci, SCI_GETLENGTH, 0, 0);
    clearTokenIndicators(sci);
    if (spans.empty() || docLen <= 0)
        return;
    for (size_t ti = 0; ti < spans.size(); ++ti) {
        const int a = spans[ti].first;
        const int b = spans[ti].second;
        const intptr_t start = anchorBytes + static_cast<intptr_t>(a);
        const intptr_t end = anchorBytes + static_cast<intptr_t>(b);
        if (start < 0 || end > docLen || end <= start)
            continue;
        const int indic = kTokenIndicatorFirst + static_cast<int>(ti % kTokenIndicatorCount);
        SendMessageW(sci, SCI_SETINDICATORCURRENT, indic, 0);
        SendMessageW(sci, SCI_INDICATORFILLRANGE, static_cast<WPARAM>(start), static_cast<LPARAM>(end - start));
    }
}

struct TokResultPayload {
    std::uint64_t generation = 0;
    std::wstring status;
    std::vector<std::pair<int, int>> spans;
    intptr_t anchorBytes = 0;
    bool applyHighlight = false;
};

void applyStatusBarWithTokenText(const std::wstring& tokenText)
{
    SendMessageW(g_nppData._nppHandle, NPPM_SETSTATUSBAR, STATUSBAR_DOC_TYPE,
        reinterpret_cast<LPARAM>(tokenText.c_str()));
}

void fillModelCombo(HWND combo)
{
    const wchar_t* items[] = {L"gpt-5",
        L"gpt-5-mini",
        L"gpt-5-nano",
        L"gpt-5-pro",
        L"gpt-5-chat-latest",
        L"gpt-5.1",
        L"gpt-5.1-mini",
        L"gpt-4.1",
        L"gpt-4o",
        L"gpt-4o-mini",
        L"gpt-4-turbo",
        L"gpt-4",
        L"gpt-3.5-turbo",
        L"o3",
        L"o4-mini",
        L"o1-preview",
        L"o1-mini",
        L"text-embedding-3-large",
        L"text-embedding-3-small",
        L"text-embedding-ada-002",
        L"cl100k_base",
        L"o200k_base"};
    for (const wchar_t* s : items)
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
}

constexpr wchar_t kDlgTooltipProp[] = L"NppTikTokenTipHwnd";

void centerDialogOnOwner(HWND hDlg)
{
    HWND owner = GetWindow(hDlg, GW_OWNER);
    if (!owner)
        owner = GetDesktopWindow();
    RECT rOwn{};
    RECT rDlg{};
    GetWindowRect(owner, &rOwn);
    GetWindowRect(hDlg, &rDlg);
    const int dlgW = rDlg.right - rDlg.left;
    const int dlgH = rDlg.bottom - rDlg.top;
    const int x = rOwn.left + ((rOwn.right - rOwn.left) - dlgW) / 2;
    const int y = rOwn.top + ((rOwn.bottom - rOwn.top) - dlgH) / 2;
    SetWindowPos(hDlg, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

HWND createBrowseButtonTooltip(HWND hDlg)
{
    HWND btn = GetDlgItem(hDlg, IDC_BROWSE_PYTHON);
    if (!btn)
        return nullptr;
    HWND tt = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hDlg,
        nullptr, g_hModule, nullptr);
    if (!tt)
        return nullptr;
    SetWindowPos(tt, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    static wchar_t s_browseTip[] =
        L"Choose python.exe. Use 64-bit Python if Notepad++ is 64-bit. Install the library with: pip install tiktoken";
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = hDlg;
    ti.uId = reinterpret_cast<UINT_PTR>(btn);
    ti.hinst = g_hModule;
    ti.lpszText = s_browseTip;
    SendMessageW(tt, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    SendMessageW(tt, TTM_SETMAXTIPWIDTH, 0, 360);
    return tt;
}

INT_PTR CALLBACK settingsDlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        (void)lParam;
        INITCOMMONCONTROLSEX icx = {sizeof(icx), ICC_BAR_CLASSES};
        InitCommonControlsEx(&icx);
        constexpr wchar_t kPluginInfo[] =
            L"NppTikToken counts tokens using OpenAI's tiktoken (same encodings as the API).\r\n"
            L"Author: Nandha Kumar Arulanandam — https://github.com/nandhakumar-arulanandam\r\n"
            L"https://github.com/openai/tiktoken\r\n\r\n"
            L"- No selection: count the whole document. With a selection: count only the highlighted text.\r\n"
            L"- Optional token highlight (below): pastel blocks per token, similar to platform.openai.com/tokenizer - UTF-8 only.\r\n"
            L"- The helper script lives in plugins\\NppTikToken\\python\\tiktoken_count.py next to this DLL.\r\n"
            L"- Version 1.0.0";
        SetDlgItemTextW(hDlg, IDC_PLUGIN_INFO, kPluginInfo);
        SetDlgItemTextW(hDlg, IDC_PYTHON_PATH, g_pythonPath.c_str());
        HWND combo = GetDlgItem(hDlg, IDC_MODEL);
        fillModelCombo(combo);
        SetDlgItemTextW(hDlg, IDC_MODEL, g_model.c_str());
        CheckDlgButton(hDlg, IDC_HIGHLIGHT_TOKENS, g_highlightTokens ? BST_CHECKED : BST_UNCHECKED);
        centerDialogOnOwner(hDlg);
        if (HWND tip = createBrowseButtonTooltip(hDlg))
            SetPropW(hDlg, kDlgTooltipProp, tip);
        return TRUE;
    }
    case WM_DESTROY: {
        if (HWND tip = reinterpret_cast<HWND>(GetPropW(hDlg, kDlgTooltipProp))) {
            DestroyWindow(tip);
            RemovePropW(hDlg, kDlgTooltipProp);
        }
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BROWSE_PYTHON: {
            wchar_t file[MAX_PATH * 2] = {};
            GetDlgItemTextW(hDlg, IDC_PYTHON_PATH, file, static_cast<int>(std::size(file)));
            OPENFILENAMEW ofn = {sizeof(ofn)};
            ofn.hwndOwner = hDlg;
            ofn.lpstrFile = file;
            ofn.nMaxFile = static_cast<DWORD>(std::size(file));
            ofn.lpstrFilter = L"Programs\0*.exe\0All\0*.*\0";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn))
                SetDlgItemTextW(hDlg, IDC_PYTHON_PATH, file);
            return TRUE;
        }
        case IDOK: {
            wchar_t py[MAX_PATH * 2] = {};
            wchar_t model[512] = {};
            GetDlgItemTextW(hDlg, IDC_PYTHON_PATH, py, static_cast<int>(std::size(py)));
            GetDlgItemTextW(hDlg, IDC_MODEL, model, static_cast<int>(std::size(model)));
            g_pythonPath = py;
            g_model = sanitizeModel(model);
            if (g_model.empty())
                g_model = L"gpt-4o";
            g_highlightTokens = IsDlgButtonChecked(hDlg, IDC_HIGHLIGHT_TOKENS) == BST_CHECKED;
            saveSettings();
            [[fallthrough]];
        }
        case IDCANCEL:
            EndDialog(hDlg, LOWORD(wParam) == IDOK ? 1 : 0);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

LRESULT CALLBACK pluginHiddenWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_TIMER:
        if (wParam == kDebounceTimerId) {
            KillTimer(hwnd, kDebounceTimerId);
            const std::uint64_t gen = ++g_generation;
            TiktokenInput input = captureUtf8ForTiktoken();
            if (input.utf8.size() > kMaxDocBytes) {
                clearTokenIndicators(getCurrentScintilla());
                applyStatusBarWithTokenText(input.fromSelection
                        ? L"Sel. tokens: (selection too large — max ~48 MB UTF-8 for this plugin)"
                        : L"Tokens: (document too large — max ~48 MB UTF-8 for this plugin)");
                return 0;
            }
            const std::wstring py = g_pythonPath;
            const std::wstring model = sanitizeModel(g_model);
            const std::wstring script = g_scriptPath;
            const bool wantHighlight = g_highlightTokens;
            const intptr_t anchorBytes = input.anchorBytes;
            const bool fromSelection = input.fromSelection;
            std::thread([gen, utf8 = std::move(input.utf8), fromSelection, anchorBytes, wantHighlight, py, model, script]() {
                std::wstring msgOut;
                TiktokenAnalysis ans;
                if (py.empty()) {
                    msgOut = fromSelection ? L"Sel. tokens: (set Python path in Plugins → NppTikToken → Settings)"
                                           : L"Tokens: (set Python path in Plugins → NppTikToken → Settings)";
                } else {
                    ans = runTiktokenAnalysis(utf8, py, script, model, wantHighlight);
                    if (ans.count.has_value()) {
                        const std::wstring num = formatTokenNumber(*ans.count);
                        if (fromSelection)
                            msgOut = L"Sel. tokens: " + num + L" (" + model + L")";
                        else
                            msgOut = L"Tokens: " + num + L" (" + model + L")";
                    } else {
                        msgOut = fromSelection
                            ? L"Sel. tokens: (error — run: pip install tiktoken; check model name and python\\tiktoken_count.py)"
                            : L"Tokens: (error — run: pip install tiktoken; check model name and python\\tiktoken_count.py)";
                    }
                }
                if (gen != g_generation)
                    return;
                auto* payload = new TokResultPayload;
                payload->generation = gen;
                payload->status = std::move(msgOut);
                payload->spans = std::move(ans.spans);
                payload->anchorBytes = anchorBytes;
                payload->applyHighlight = wantHighlight && ans.spansLineOk && ans.count.has_value();
                PostMessageW(g_hiddenHwnd, WM_TOK_RESULT, 0, reinterpret_cast<LPARAM>(payload));
            }).detach();
        }
        return 0;
    case WM_TOK_RESULT: {
        (void)wParam;
        std::unique_ptr<TokResultPayload> pl(reinterpret_cast<TokResultPayload*>(lParam));
        if (!pl || pl->generation != g_generation)
            return 0;
        applyStatusBarWithTokenText(pl->status);
        HWND sci = getCurrentScintilla();
        if (!pl->applyHighlight || SendMessageW(sci, SCI_GETCODEPAGE, 0, 0) != SC_CP_UTF8)
            clearTokenIndicators(sci);
        else
            applyTokenSpanHighlights(sci, pl->spans, pl->anchorBytes);
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void requestTokenRecalc()
{
    if (!g_hiddenHwnd)
        return;
    KillTimer(g_hiddenHwnd, kDebounceTimerId);
    SetTimer(g_hiddenHwnd, kDebounceTimerId, 400, nullptr);
}

void createHiddenWindow()
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = pluginHiddenWndProc;
        wc.hInstance = g_hModule;
        wc.lpszClassName = L"NppTikTokenMsgWnd";
        RegisterClassW(&wc);
        registered = true;
    }
    g_hiddenHwnd = CreateWindowExW(0, L"NppTikTokenMsgWnd", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_hModule, nullptr);
}

void destroyHiddenWindow()
{
    if (g_hiddenHwnd) {
        KillTimer(g_hiddenHwnd, kDebounceTimerId);
        DestroyWindow(g_hiddenHwnd);
        g_hiddenHwnd = nullptr;
    }
}

void openSettings()
{
    DialogBoxParamW(g_hModule, MAKEINTRESOURCEW(IDD_SETTINGS), g_nppData._nppHandle, settingsDlgProc, 0);
    requestTokenRecalc();
}

void cmdSettings() { openSettings(); }

FuncItem g_funcItem[] = {{L"Settings...", cmdSettings, 0, false, nullptr}};

} // namespace detail

extern "C" __declspec(dllexport) void setInfo(NppData nppData)
{
    detail::g_nppData = nppData;
}

extern "C" __declspec(dllexport) const wchar_t* getName() { return L"NppTikToken"; }

extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* nbF)
{
    *nbF = sizeof(detail::g_funcItem) / sizeof(detail::g_funcItem[0]);
    return detail::g_funcItem;
}

extern "C" __declspec(dllexport) void beNotified(SCNotification* notifyCode)
{
    if (!notifyCode)
        return;
    const auto code = notifyCode->nmhdr.code;
    if (code == NPPN_READY) {
        detail::initPaths();
        detail::loadSettings();
        detail::createHiddenWindow();
        detail::requestTokenRecalc();
    } else if (code == NPPN_SHUTDOWN) {
        detail::clearTokenIndicators(detail::g_nppData._scintillaMainHandle);
        detail::clearTokenIndicators(detail::g_nppData._scintillaSecondHandle);
        detail::destroyHiddenWindow();
    } else if (code == NPPN_BUFFERACTIVATED) {
        detail::requestTokenRecalc();
    } else if (code == SCN_UPDATEUI) {
        if (notifyCode->updated & (SC_UPDATE_CONTENT | SC_UPDATE_SELECTION))
            detail::requestTokenRecalc();
    } else if (code == SCN_MODIFIED) {
        detail::requestTokenRecalc();
    }
}

extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) { return 0; }

extern "C" __declspec(dllexport) BOOL isUnicode() { return TRUE; }
