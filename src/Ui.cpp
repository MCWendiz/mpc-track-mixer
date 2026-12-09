// MPC Track Mixer - settings window and the per-track volume popup.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#include "Common.h"
#include "State.h"
#include "Ui.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

using namespace Gdiplus;

namespace {

const UINT WM_TM_REFRESH = WM_APP + 1;
const UINT WM_TM_OPEN = WM_APP + 2;
const wchar_t* kMsgClass = L"MPCTrackMixerMsg";
const wchar_t* kPopupClass = L"MPCTrackMixerVolumes";
const wchar_t* kSettingsClass = L"MPCTrackMixerSettings";

HINSTANCE g_inst;
HWND g_msg, g_popup, g_settings;
// TRACKMIXER_DEBUG_UI=popup,settings: show the volume popup without hovering / open the settings window
// with the first file (used to check the drawing without driving the mouse)
bool g_dbgPopup, g_dbgSettings, g_dbgSettingsDone;
HANDLE g_ready;
std::once_flag g_once;

// ================================================================ theme (follows MPC-HC's modern theme)
struct Theme {
    bool dark;
    Color bg, row, rowHot, text, text2, barBg, barFill, frame, accent, accentHot, check;
};

DWORD RegDword(HKEY root, const wchar_t* key, const wchar_t* name, DWORD def)
{
    DWORD v = def, sz = sizeof(v), type = 0;
    HKEY h;
    if (RegOpenKeyExW(root, key, 0, KEY_READ, &h) == ERROR_SUCCESS) {
        if (RegQueryValueExW(h, name, nullptr, &type, (BYTE*)&v, &sz) != ERROR_SUCCESS || type != REG_DWORD) v = def;
        RegCloseKey(h);
    }
    return v;
}

Theme CurrentTheme()
{
    const wchar_t* mpc = L"Software\\MPC-HC\\MPC-HC\\Settings";
    bool dark;
    if (!RegDword(HKEY_CURRENT_USER, mpc, L"MPCTheme", 1)) dark = false;
    else {
        DWORD mode = RegDword(HKEY_CURRENT_USER, mpc, L"ModernThemeMode", 2);
        if (mode == 0) dark = true;
        else if (mode == 1) dark = false;
        else dark = RegDword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", 1) == 0;
    }
    Theme t;
    t.dark = dark;
    if (dark) {
        t.bg = Color(255, 32, 32, 32);
        t.row = Color(255, 40, 40, 40);
        t.rowHot = Color(255, 54, 54, 54);
        t.text = Color(255, 255, 255, 255);
        t.text2 = Color(255, 160, 160, 160);
        t.barBg = Color(255, 23, 23, 23);       // MPC-HC volume control, dark
        t.barFill = Color(255, 60, 60, 60);
        t.frame = Color(255, 0, 0, 0);
        t.accent = Color(255, 72, 72, 72);
        t.accentHot = Color(255, 86, 86, 86);
        t.check = Color(255, 210, 210, 210);
    } else {
        t.bg = Color(255, 249, 249, 249);
        t.row = Color(255, 255, 255, 255);
        t.rowHot = Color(255, 236, 236, 236);
        t.text = Color(255, 0, 0, 0);
        t.text2 = Color(255, 96, 96, 96);
        t.barBg = Color(255, 240, 240, 240);    // MPC-HC volume control, light
        t.barFill = Color(255, 130, 215, 146);
        t.frame = Color(255, 160, 160, 160);
        t.accent = Color(255, 210, 210, 210);
        t.accentHot = Color(255, 196, 196, 196);
        t.check = Color(255, 40, 40, 40);
    }
    return t;
}

// ================================================================ drawing helpers
RectF Inflate(RectF r, float d) { return RectF(r.X - d, r.Y - d, r.Width + 2 * d, r.Height + 2 * d); }
bool Contains(const RectF& r, float x, float y) { return x >= r.X && x < r.X + r.Width && y >= r.Y && y < r.Y + r.Height; }

void Snap(RectF& r)
{
    r.X = std::floor(r.X);
    r.Y = std::floor(r.Y);
    r.Width = std::floor(r.Width);
    r.Height = std::floor(r.Height);
}

void Text(Graphics& g, const std::wstring& s, const Font& f, RectF r, const Color& c, StringAlignment h = StringAlignmentNear,
          StringTrimming trim = StringTrimmingEllipsisCharacter, bool wrap = false)
{
    StringFormat sf;
    INT flags = wrap ? 0 : StringFormatFlagsNoWrap;
    if (CurrentLanguage().rtl) {
        // Arabic and Hebrew read right to left (so punctuation and numbers land where they belong),
        // while the layout itself stays left-aligned: in that direction "far" is the left edge
        flags |= StringFormatFlagsDirectionRightToLeft;
        if (h == StringAlignmentNear) h = StringAlignmentFar;
        else if (h == StringAlignmentFar) h = StringAlignmentNear;
    }
    sf.SetAlignment(h);
    sf.SetLineAlignment(wrap ? StringAlignmentNear : StringAlignmentCenter);
    sf.SetTrimming(trim);
    sf.SetFormatFlags(flags);
    SolidBrush b(c);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
}

float TextWidth(Graphics& g, const std::wstring& s, const Font& f)
{
    RectF out;
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    g.MeasureString(s.c_str(), -1, &f, PointF(0, 0), &sf, &out);
    return out.Width;
}

float TextHeightWrapped(Graphics& g, const std::wstring& s, const Font& f, float width)
{
    RectF out;
    g.MeasureString(s.c_str(), -1, &f, RectF(0, 0, width, 10000), nullptr, &out);
    return out.Height;
}

// The font for the interface language: Segoe UI has no Chinese, Japanese, Korean, Thai or Indic letters.
const wchar_t* UiFont()
{
    static const wchar_t* name = nullptr;
    if (!name) {
        const wchar_t* want = CurrentLanguage().font;
        name = L"Segoe UI";
        if (want) {
            FontFamily fam(want);
            if (fam.IsAvailable()) name = want;
        }
    }
    return name;
}

// width of the widest mode name, so the mode buttons fit every language
float ModeTextWidth(Graphics& g, const Font& f)
{
    float w = 0;
    for (int k = 0; k < MODE_COUNT; k++) w = std::max(w, TextWidth(g, S().mode[k], f));
    return w;
}

// Volume bar in the style of MPC-HC's toolbar volume control: dark track, filled part, frame, "NN%".
void DrawBar(Graphics& g, RectF r, float value, const Theme& t, const Font& f, bool hot, bool dim)
{
    Snap(r);
    SolidBrush bg(t.barBg);
    g.FillRectangle(&bg, r);
    float frac = std::clamp(value / MAX_GAIN, 0.0f, 1.0f);
    Color fc = t.barFill;
    if (hot) fc = Color(255, (BYTE)std::min(255, fc.GetR() + 18), (BYTE)std::min(255, fc.GetG() + 18), (BYTE)std::min(255, fc.GetB() + 18));
    if (dim) fc = Color(150, fc.GetR(), fc.GetG(), fc.GetB());
    SolidBrush fill(fc);
    g.FillRectangle(&fill, RectF(r.X, r.Y, std::round(r.Width * frac), r.Height));
    // mark where 100 % is
    Pen tick(Color(dim ? 60 : 110, t.text2.GetR(), t.text2.GetG(), t.text2.GetB()), 1.0f);
    float x = std::round(r.X + r.Width / MAX_GAIN) + 0.5f;
    g.DrawLine(&tick, x, r.Y + 2, x, r.Y + r.Height - 2);
    Pen frame(t.frame, 1.0f);
    g.DrawRectangle(&frame, r.X, r.Y, r.Width - 1, r.Height - 1);
    wchar_t txt[16];
    swprintf_s(txt, L"%d%%", (int)std::lround(value * 100.0f));
    Text(g, txt, f, r, dim ? t.text2 : t.text, StringAlignmentCenter);
}

float BarValueAt(const RectF& bar, float x)
{
    float v = std::clamp((x - bar.X) / bar.Width, 0.0f, 1.0f) * MAX_GAIN;
    v = std::round(v * 100.0f) / 100.0f;
    if (std::fabs(v - 1.0f) <= 0.03f) v = 1.0f;   // sticks to 100 %
    return v;
}

float WheelStep(WPARAM wp) { return (GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA) * 0.05f; }

// ================================================================ MPC-HC windows
HWND FindMpcMain()
{
    HWND found = nullptr;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 64);
        if (wcsncmp(cls, L"MediaPlayerClassic", 18) == 0) {
            *(HWND*)lp = h;
            return FALSE;
        }
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

HWND FindVolumeCtrl(HWND main)
{
    HWND found = nullptr;
    if (!main) return nullptr;
    EnumChildWindows(main, [](HWND h, LPARAM lp) -> BOOL {
        wchar_t cls[64] = {};
        GetClassNameW(h, cls, 64);
        if (_wcsicmp(cls, TRACKBAR_CLASSW) == 0) {
            *(HWND*)lp = h;
            return FALSE;
        }
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

float ScaleOf(HWND h)
{
    UINT dpi = h ? GetDpiForWindow(h) : 96;
    return (dpi ? dpi : 96) / 96.0f;
}

void RefreshAll();

// ================================================================ volume popup above MPC-HC's volume control
struct PopupRow {
    RectF label, bar;
};

struct Popup {
    bool visible = false;
    RECT rc{};
    float scale = 1.0f;
    std::vector<PopupRow> rows;
    std::shared_ptr<Session> ses;
    int drag = -1;
    int hot = -1;
    ULONGLONG hoverStart = 0, lastInside = 0, lastFind = 0;
    HWND mpc = nullptr, vol = nullptr;
} P;

// Top of the bars docked above MPC-HC's toolbar (the seek bar), so the popup opens above them.
int AnchorTop(const RECT& vr)
{
    struct Ctx {
        HWND main;
        RECT tb;
        int top;
    } ctx{ P.mpc, {}, vr.top };
    HWND tb = GetParent(P.vol);
    if (!tb || !GetWindowRect(tb, &ctx.tb)) return vr.top;
    ctx.top = ctx.tb.top;
    for (int pass = 0; pass < 4; pass++) {   // walk up through bars stacked on top of each other
        const int before = ctx.top;
        ctx.tb.top = ctx.top;
        EnumChildWindows(P.mpc, [](HWND h, LPARAM lp) -> BOOL {
            auto* c = (Ctx*)lp;
            if (GetParent(h) != c->main || !IsWindowVisible(h)) return TRUE;
            RECT r;
            GetWindowRect(h, &r);
            if (std::abs(r.bottom - c->tb.top) <= 3 && r.top < c->tb.top && r.bottom - r.top < 160 && r.left < c->tb.right && r.right > c->tb.left)
                c->top = std::min<int>(c->top, r.top);
            return TRUE;
        }, (LPARAM)&ctx);
        if (ctx.top == before) break;
    }
    return ctx.top;
}

void PopupLayout(Session& s, const RECT& vr)
{
    const float sc = P.scale;
    const int n = s.TrackCount();
    // same size as MPC-HC's own volume bar: the trackbar window minus the strip MPC-HC leaves on its right
    const float rowH = std::max<float>((float)(vr.bottom - vr.top), std::round(16 * sc));
    const float barW = std::max<float>((float)(vr.right - vr.left) - std::round(2 * sc), std::round(60 * sc));
    const float gap = std::round(6 * sc), pad = std::round(8 * sc), space = std::round(10 * sc);

    Bitmap tmp(1, 1, PixelFormat32bppPARGB);
    Graphics g(&tmp);
    FontFamily fam(UiFont());
    Font f(&fam, std::round(13 * sc), FontStyleRegular, UnitPixel);
    float labelW = 0;
    for (auto& t : s.tracks) labelW = std::max(labelW, TextWidth(g, t.name, f));
    labelW = std::min(std::ceil(labelW + 6 * sc), std::round(280 * sc));

    const float W = pad + labelW + space + barW + pad;
    const float H = pad * 2 + n * rowH + (n - 1) * gap;
    P.rows.assign(n, PopupRow());
    for (int i = 0; i < n; i++) {
        float y = pad + i * (rowH + gap);
        P.rows[i].label = RectF(pad, y, labelW, rowH);
        P.rows[i].bar = RectF(pad + labelW + space, y, barW, rowH);
    }
    int w = (int)std::ceil(W), h = (int)std::ceil(H);
    int right = vr.left + (int)barW + (int)pad;               // bars end where MPC-HC's volume bar ends
    int bottom = AnchorTop(vr) - (int)std::round(4 * sc);     // rows start above the seek bar
    P.rc = { right - w, bottom - h, right, bottom };
}

void PopupRender()
{
    if (!P.ses) return;
    Session& s = *P.ses;
    const int w = P.rc.right - P.rc.left, h = P.rc.bottom - P.rc.top;
    if (w <= 0 || h <= 0) return;
    const Theme t = CurrentTheme();

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) {
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    {
        Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&bmp);
        g.Clear(Color(1, 0, 0, 0));   // practically invisible, but still catches the mouse
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        FontFamily fam(UiFont());
        const float em = std::round(13 * P.scale);
        Font f(&fam, em, FontStyleRegular, UnitPixel);
        for (int i = 0; i < (int)P.rows.size() && i < s.TrackCount(); i++) {
            const bool mixed = s.GainFor(i) > 0.0f || (s.mode.load() == MODE_ALL);
            const bool dim = !s.Checked(i);
            // name with a thin black outline: readable over any picture
            GraphicsPath path;
            StringFormat sf;
            sf.SetAlignment(StringAlignmentFar);
            sf.SetLineAlignment(StringAlignmentCenter);
            sf.SetFormatFlags(StringFormatFlagsNoWrap);
            sf.SetTrimming(StringTrimmingEllipsisCharacter);
            path.AddString(s.tracks[i].name.c_str(), -1, &fam, FontStyleRegular, em, P.rows[i].label, &sf);
            Pen outline(Color(dim ? 150 : 235, 0, 0, 0), std::max(2.0f, 3.0f * P.scale));
            outline.SetLineJoin(LineJoinRound);
            g.DrawPath(&outline, &path);
            SolidBrush fill(dim ? Color(200, 175, 175, 175) : Color(255, 255, 255, 255));
            g.FillPath(&fill, &path);
            g.SetSmoothingMode(SmoothingModeNone);
            DrawBar(g, P.rows[i].bar, s.vol[i].load(), t, f, P.hot == i || P.drag == i, dim);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            (void)mixed;
        }
    }
    POINT dst = { P.rc.left, P.rc.top }, src = { 0, 0 };
    SIZE size = { w, h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_popup, screen, &dst, &size, mem, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void PopupShow(const std::shared_ptr<Session>& s, const RECT& vr)
{
    {
        RECT ch = {}, th = {}, cl = {};
        SendMessageW(P.vol, TBM_GETCHANNELRECT, 0, (LPARAM)&ch);
        SendMessageW(P.vol, TBM_GETTHUMBRECT, 0, (LPARAM)&th);
        GetClientRect(P.vol, &cl);
        TmLog(L"volume ctrl: window %ld,%ld-%ld,%ld client %ldx%ld channel %ld,%ld-%ld,%ld thumb %ld,%ld-%ld,%ld style %08lX", vr.left, vr.top,
              vr.right, vr.bottom, cl.right, cl.bottom, ch.left, ch.top, ch.right, ch.bottom, th.left, th.top, th.right, th.bottom,
              (DWORD)GetWindowLongPtrW(P.vol, GWL_STYLE));
    }
    P.ses = s;
    P.scale = ScaleOf(P.vol);
    PopupLayout(*s, vr);
    SetWindowLongPtrW(g_popup, GWLP_HWNDPARENT, (LONG_PTR)P.mpc);
    PopupRender();
    SetWindowPos(g_popup, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    P.visible = true;
}

void PopupHide()
{
    if (!P.visible) return;
    if (GetCapture() == g_popup) ReleaseCapture();
    ShowWindow(g_popup, SW_HIDE);
    P.visible = false;
    P.drag = P.hot = -1;
    P.ses.reset();
}

int PopupHitBar(float x, float y)
{
    for (int i = 0; i < (int)P.rows.size(); i++)
        if (Contains(Inflate(P.rows[i].bar, 2), x, y)) return i;
    return -1;
}

int PopupHitLabel(float x, float y)
{
    for (int i = 0; i < (int)P.rows.size(); i++)
        if (Contains(P.rows[i].label, x, y)) return i;
    return -1;
}

void PopupTick()
{
    const ULONGLONG now = GetTickCount64();
    auto s = GetActiveSession();
    if (!s || !s->Mixing()) {
        PopupHide();
        return;
    }
    if (!P.mpc || !IsWindow(P.mpc) || !P.vol || !IsWindow(P.vol) || now - P.lastFind > 2000) {
        P.mpc = FindMpcMain();
        P.vol = FindVolumeCtrl(P.mpc);
        P.lastFind = now;
    }
    if (!P.vol || !IsWindowVisible(P.vol) || IsIconic(P.mpc)) {
        PopupHide();
        return;
    }
    RECT vr;
    GetWindowRect(P.vol, &vr);
    POINT pt;
    GetCursorPos(&pt);
    RECT vrx = vr;
    InflateRect(&vrx, 2, 4);
    const bool overVol = PtInRect(&vrx, pt) != 0;
    bool overPopup = false;
    if (P.visible) {
        RECT pr = P.rc;
        InflateRect(&pr, 10, 10);
        pr.bottom = std::max(pr.bottom, vr.top + 4);   // the gap between popup and control
        overPopup = PtInRect(&pr, pt) != 0;
    }

    bool want = false;
    if (P.drag >= 0) {
        want = true;
    } else if (overVol || overPopup) {
        P.lastInside = now;
        if (P.visible) want = true;
        else {
            if (!P.hoverStart) P.hoverStart = now;
            want = now - P.hoverStart >= 150;
        }
    } else {
        P.hoverStart = 0;
        want = P.visible && now - P.lastInside < 400;
    }

    if (g_dbgPopup) want = true;
    if (!want) {
        PopupHide();
        return;
    }
    if (!P.visible || P.ses != s) {
        PopupShow(s, vr);
        return;
    }
    // follow the control if MPC-HC moved or resized
    RECT old = P.rc;
    PopupLayout(*s, vr);
    if (!EqualRect(&old, &P.rc)) PopupRender();
}

LRESULT CALLBACK PopupProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        if (!P.ses) break;
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        int i = PopupHitBar(x, y);
        if (i >= 0) {
            if (msg == WM_LBUTTONDBLCLK) {
                P.ses->ResetVolume(i);
            } else {
                P.drag = i;
                SetCapture(h);
                P.ses->SetVolume(i, BarValueAt(P.rows[i].bar, x), false);
            }
            PopupRender();
            RefreshAll();
        } else if ((i = PopupHitLabel(x, y)) >= 0 && msg == WM_LBUTTONDOWN) {
            P.ses->ToggleTrack(i);
            PopupRender();
            RefreshAll();
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!P.ses) break;
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (P.drag >= 0) {
            P.ses->SetVolume(P.drag, BarValueAt(P.rows[P.drag].bar, x), false);
            PopupRender();
            RefreshAll();
        } else {
            int hot = PopupHitBar(x, y);
            if (hot != P.hot) {
                P.hot = hot;
                PopupRender();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (P.drag >= 0 && P.ses) {
            P.ses->SetVolume(P.drag, P.ses->vol[P.drag].load(), true);
            P.drag = -1;
            ReleaseCapture();
            PopupRender();
        }
        return 0;
    case WM_CAPTURECHANGED:
        P.drag = -1;
        return 0;
    case WM_MOUSEWHEEL: {
        if (!P.ses) break;
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        int i = PopupHitBar((float)pt.x, (float)pt.y);
        if (i >= 0) {
            P.ses->SetVolume(i, std::round((P.ses->vol[i].load() + WheelStep(wp)) * 20.0f) / 20.0f, true);
            PopupRender();
            RefreshAll();
        }
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ================================================================ settings window
enum HitKind { H_MODE, H_CHECK, H_BAR, H_FMODE, H_FREMOVE, H_ADD };
struct Hit {
    RectF r;
    int kind, i, m;
};

struct Settings_ {
    float scale = 1.0f;
    std::vector<Hit> hits;
    int hot = -1;
    int drag = -1;
    RectF dragBar;
    std::vector<FolderRule> rules;
    float contentH = 0;
    float scrollY = 0;
    bool tracking = false;
} W;

const wchar_t* ShortMode(int m)
{
    return S().mode[m];
}

void Segments(Graphics& g, RectF r, int sel, const Font& f, const Theme& t, int kind, int idx)
{
    Snap(r);
    const float segW = std::floor(r.Width / MODE_COUNT);
    for (int k = 0; k < MODE_COUNT; k++) {
        RectF sr(r.X + k * segW, r.Y, k == MODE_COUNT - 1 ? r.Width - k * segW : segW, r.Height);
        int hi = (int)W.hits.size();
        W.hits.push_back({ sr, kind, idx, k });
        bool hot = W.hot == hi;
        SolidBrush b(k == sel ? (hot ? t.accentHot : t.accent) : (hot ? t.rowHot : t.row));
        g.FillRectangle(&b, sr);
        Text(g, ShortMode(k), f, sr, k == sel ? t.text : t.text2, StringAlignmentCenter);
    }
    Pen frame(t.dark ? Color(255, 70, 70, 70) : Color(255, 200, 200, 200), 1.0f);
    g.DrawRectangle(&frame, r.X, r.Y, r.Width - 1, r.Height - 1);
    for (int k = 1; k < MODE_COUNT; k++) g.DrawLine(&frame, r.X + k * segW, r.Y, r.X + k * segW, r.Y + r.Height - 1);
}

void CheckBox(Graphics& g, RectF box, bool on, bool hot, const Theme& t)
{
    Snap(box);
    SolidBrush b(on ? t.check : (hot ? t.rowHot : t.row));
    g.FillRectangle(&b, box);
    Pen frame(on ? t.check : (t.dark ? Color(255, 120, 120, 120) : Color(255, 120, 120, 120)), 1.0f);
    g.DrawRectangle(&frame, box.X, box.Y, box.Width - 1, box.Height - 1);
    if (on) {
        SmoothingMode sm = g.GetSmoothingMode();
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        Pen p(t.dark ? Color(255, 20, 20, 20) : Color(255, 255, 255, 255), std::max(1.5f, box.Width / 8));
        PointF pts[] = { PointF(box.X + box.Width * 0.22f, box.Y + box.Height * 0.52f),
                         PointF(box.X + box.Width * 0.42f, box.Y + box.Height * 0.72f),
                         PointF(box.X + box.Width * 0.78f, box.Y + box.Height * 0.30f) };
        g.DrawLines(&p, pts, 3);
        g.SetSmoothingMode(sm);
    }
}

// Lays out and (optionally) draws the whole window; returns the content height.
float SettingsPaint(Graphics& g, float width, bool draw)
{
    const float s = W.scale;
    const Theme t = CurrentTheme();
    FontFamily fam(UiFont());
    Font fTitle(&fam, std::round(15 * s), FontStyleBold, UnitPixel);
    Font fBody(&fam, std::round(13 * s), FontStyleRegular, UnitPixel);
    Font fSmall(&fam, std::round(12 * s), FontStyleRegular, UnitPixel);
    W.hits.clear();
    if (draw) {
        g.Clear(t.bg);
        g.TranslateTransform(0, -W.scrollY);
    }
    const float x0 = std::round(16 * s), w = width - 2 * x0;
    float y = std::round(14 * s);
    auto section = [&](const wchar_t* name) {
        if (draw) Text(g, name, fSmall, RectF(x0, y, w, std::round(18 * s)), t.text2);
        y += std::round(22 * s);
    };

    auto ses = GetActiveSession();
    if (draw) Text(g, ses ? FileNameOf(ses->path) : std::wstring(S().noFile), fTitle, RectF(x0, y, w, std::round(22 * s)), t.text);
    y += std::round(32 * s);

    if (ses) {
        section(S().sectionMode);
        const float modeW = std::min(w, std::max(std::round(480 * s), 3 * std::ceil(ModeTextWidth(g, fBody) + 28 * s)));
        Segments(g, RectF(x0, y, modeW, std::round(30 * s)), ses->mode.load(), fBody, t, H_MODE, -1);
        if (!draw) { /* hits were still recorded */ }
        y += std::round(44 * s);

        section(S().sectionTracks);
        const int n = ses->TrackCount();
        if (n < 2) {
            if (draw) Text(g, S().oneTrack, fBody, RectF(x0, y, w, std::round(22 * s)), t.text2);
            y += std::round(30 * s);
        } else {
            const float rowH = std::round(30 * s), nameW = std::round(210 * s);
            for (int i = 0; i < n; i++) {
                const bool on = ses->Checked(i);
                RectF checkArea(x0, y, std::round(26 * s) + nameW, rowH);
                int hc = (int)W.hits.size();
                W.hits.push_back({ checkArea, H_CHECK, i, 0 });
                RectF bar(x0 + std::round(26 * s) + nameW + std::round(10 * s), y + std::round(3 * s), 0, rowH - std::round(6 * s));
                bar.Width = x0 + w - bar.X;
                int hb = (int)W.hits.size();
                W.hits.push_back({ bar, H_BAR, i, 0 });
                if (draw) {
                    float box = std::round(16 * s);
                    CheckBox(g, RectF(x0, y + (rowH - box) / 2, box, box), on, W.hot == hc, t);
                    Text(g, ses->tracks[i].name, fBody, RectF(x0 + std::round(26 * s), y, nameW, rowH), on ? t.text : t.text2);
                    g.SetSmoothingMode(SmoothingModeNone);
                    DrawBar(g, bar, ses->vol[i].load(), t, fSmall, W.hot == hb || W.drag == i, !on);
                    g.SetSmoothingMode(SmoothingModeAntiAlias);
                }
                y += rowH + std::round(6 * s);
            }
            if (draw) Text(g, S().resetHint, fSmall, RectF(x0, y, w, std::round(18 * s)), t.text2);
            y += std::round(26 * s);
        }
        if (draw) {
            Pen div(t.dark ? Color(255, 56, 56, 56) : Color(255, 222, 222, 222), 1.0f);
            g.DrawLine(&div, x0, y + 0.5f, x0 + w, y + 0.5f);
        }
        y += std::round(14 * s);
    }

    section(S().sectionFolders);
    if (W.rules.empty()) {
        if (draw) Text(g, S().noFolders, fBody, RectF(x0, y, w, std::round(22 * s)), t.text2);
        y += std::round(28 * s);
    }
    const float segW = std::min(std::round(w * 0.72f), std::max(std::round(300 * s), 3 * std::ceil(ModeTextWidth(g, fSmall) + 16 * s)));
    const float rowH = std::round(30 * s), xBtn = std::round(28 * s);
    for (int i = 0; i < (int)W.rules.size(); i++) {
        const float pathW = w - segW - xBtn - std::round(16 * s);
        if (draw) Text(g, W.rules[i].path, fBody, RectF(x0, y, pathW, rowH), t.text, StringAlignmentNear, StringTrimmingEllipsisPath);
        Segments(g, RectF(x0 + pathW + std::round(8 * s), y + std::round(2 * s), segW, rowH - std::round(4 * s)), W.rules[i].mode, fSmall, t, H_FMODE, i);
        RectF rm(x0 + w - xBtn, y + std::round(2 * s), xBtn, rowH - std::round(4 * s));
        int hr = (int)W.hits.size();
        W.hits.push_back({ rm, H_FREMOVE, i, 0 });
        if (draw) {
            SolidBrush b(W.hot == hr ? t.rowHot : t.bg);
            g.FillRectangle(&b, rm);
            Text(g, L"✕", fBody, rm, W.hot == hr ? t.text : t.text2, StringAlignmentCenter);
        }
        y += rowH + std::round(6 * s);
    }
    y += std::round(4 * s);
    RectF add(x0, y, std::max(std::round(180 * s), std::ceil(TextWidth(g, S().addFolder, fBody) + 36 * s)), std::round(30 * s));
    int ha = (int)W.hits.size();
    W.hits.push_back({ add, H_ADD, 0, 0 });
    // the drop hint goes next to the button, or under it when it is too long for that
    const float hintX = add.X + add.Width + std::round(12 * s), hintW = x0 + w - hintX;
    const bool hintBeside = TextWidth(g, S().dropHint, fSmall) + 8 * s <= hintW;
    if (draw) {
        SolidBrush b(W.hot == ha ? t.accentHot : t.accent);
        g.FillRectangle(&b, add);
        Text(g, S().addFolder, fBody, add, t.text, StringAlignmentCenter);
        if (hintBeside) Text(g, S().dropHint, fSmall, RectF(hintX, y, hintW, add.Height), t.text2);
    }
    y += add.Height + std::round(14 * s);
    if (!hintBeside) {
        const float dh = TextHeightWrapped(g, S().dropHint, fSmall, w);
        if (draw) Text(g, S().dropHint, fSmall, RectF(x0, y - std::round(6 * s), w, dh + 4), t.text2, StringAlignmentNear, StringTrimmingNone, true);
        y += dh + std::round(4 * s);
    }
    float hintH = TextHeightWrapped(g, S().foldersHint, fSmall, w);
    if (draw) Text(g, S().foldersHint, fSmall, RectF(x0, y, w, hintH + 4), t.text2, StringAlignmentNear, StringTrimmingNone, true);
    y += hintH + std::round(16 * s);

    if (draw) g.ResetTransform();
    // hit rects are in content coordinates; shift them to the window
    for (auto& h : W.hits) h.r.Y -= W.scrollY;
    return y;
}

void SettingsResize()
{
    if (!g_settings) return;
    W.scale = ScaleOf(g_settings);
    const float width = std::round(660 * W.scale);
    Bitmap tmp(1, 1, PixelFormat32bppPARGB);
    Graphics g(&tmp);
    float savedScroll = W.scrollY;
    W.scrollY = 0;
    W.contentH = SettingsPaint(g, width, false);
    W.scrollY = savedScroll;

    HMONITOR mon = MonitorFromWindow(g_settings, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    const int maxH = (int)((mi.rcWork.bottom - mi.rcWork.top) * 0.85);
    RECT r = { 0, 0, (LONG)width, (LONG)std::ceil(W.contentH) };
    DWORD style = (DWORD)GetWindowLongPtrW(g_settings, GWL_STYLE), ex = (DWORD)GetWindowLongPtrW(g_settings, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&r, style, FALSE, ex, GetDpiForWindow(g_settings));
    int ww = r.right - r.left, wh = std::min<int>(r.bottom - r.top, maxH);
    SetWindowPos(g_settings, nullptr, 0, 0, ww, wh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr;
    GetClientRect(g_settings, &cr);
    W.scrollY = std::clamp(W.scrollY, 0.0f, std::max(0.0f, W.contentH - (cr.bottom - cr.top)));
    InvalidateRect(g_settings, nullptr, FALSE);
}

int SettingsHit(float x, float y)
{
    for (int i = (int)W.hits.size() - 1; i >= 0; i--)
        if (Contains(W.hits[i].r, x, y)) return i;
    return -1;
}

bool PickFolder(HWND owner, std::wstring& out)
{
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return false;
    DWORD opt = 0;
    d->GetOptions(&opt);
    d->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (d->Show(owner) != S_OK) return false;
    ComPtr<IShellItem> it;
    if (FAILED(d->GetResult(&it))) return false;
    PWSTR p = nullptr;
    if (FAILED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return false;
    out = p;
    CoTaskMemFree(p);
    return true;
}

void AddFolder(std::wstring path)
{
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    std::wstring norm = NormalizeDir(path);
    for (auto& r : W.rules)
        if (_wcsicmp(NormalizeDir(r.path).c_str(), norm.c_str()) == 0) return;
    FolderRule r;
    r.path = path;
    r.mode = MODE_ALL;
    W.rules.push_back(r);
    Settings::SetFolders(W.rules);
}

void SettingsClick(int hi, float x, bool dbl)
{
    if (hi < 0 || hi >= (int)W.hits.size()) return;
    const Hit h = W.hits[hi];
    auto ses = GetActiveSession();
    switch (h.kind) {
    case H_MODE:
        if (ses) ses->SetMode(h.m);
        break;
    case H_CHECK:
        if (ses && !dbl) ses->ToggleTrack(h.i);
        break;
    case H_BAR:
        if (!ses) break;
        if (dbl) ses->ResetVolume(h.i);
        else {
            W.drag = h.i;
            W.dragBar = h.r;
            SetCapture(g_settings);
            ses->SetVolume(h.i, BarValueAt(h.r, x), false);
        }
        break;
    case H_FMODE:
        if (h.i < (int)W.rules.size()) {
            W.rules[h.i].mode = h.m;
            Settings::SetFolders(W.rules);
        }
        break;
    case H_FREMOVE:
        if (h.i < (int)W.rules.size()) {
            W.rules.erase(W.rules.begin() + h.i);
            Settings::SetFolders(W.rules);
            W.hot = -1;
        }
        break;
    case H_ADD: {
        std::wstring p;
        if (PickFolder(g_settings, p)) AddFolder(p);
        break;
    }
    }
    SettingsResize();
    if (P.visible) PopupRender();
}

LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
        if (cw > 0 && ch > 0) {
            Bitmap bmp(cw, ch, PixelFormat32bppPARGB);
            {
                Graphics g(&bmp);
                g.SetSmoothingMode(SmoothingModeAntiAlias);
                g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
                SettingsPaint(g, (float)cw, true);
            }
            Graphics out(dc);
            out.DrawImage(&bmp, 0, 0, cw, ch);
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
        if (!W.tracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            W.tracking = true;
        }
        if (W.drag >= 0) {
            if (auto ses = GetActiveSession()) ses->SetVolume(W.drag, BarValueAt(W.dragBar, x), false);
            InvalidateRect(h, nullptr, FALSE);
            if (P.visible) PopupRender();
            return 0;
        }
        int hot = SettingsHit(x, y);
        if (hot != W.hot) {
            W.hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        W.tracking = false;
        if (W.hot != -1) {
            W.hot = -1;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        SettingsClick(SettingsHit((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp)), (float)GET_X_LPARAM(lp), msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_LBUTTONUP:
        if (W.drag >= 0) {
            if (auto ses = GetActiveSession()) ses->SetVolume(W.drag, ses->vol[W.drag].load(), true);
            W.drag = -1;
            ReleaseCapture();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        W.drag = -1;
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        int hi = SettingsHit((float)pt.x, (float)pt.y);
        auto ses = GetActiveSession();
        if (hi >= 0 && W.hits[hi].kind == H_BAR && ses) {
            int i = W.hits[hi].i;
            ses->SetVolume(i, std::round((ses->vol[i].load() + WheelStep(wp)) * 20.0f) / 20.0f, true);
            if (P.visible) PopupRender();
        } else {
            RECT cr;
            GetClientRect(h, &cr);
            W.scrollY = std::clamp(W.scrollY - GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 60 * W.scale, 0.0f,
                                   std::max(0.0f, W.contentH - (cr.bottom - cr.top)));
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) {
            wchar_t p[MAX_PATH * 2];
            if (DragQueryFileW(drop, i, p, (UINT)std::size(p))) {
                DWORD a = GetFileAttributesW(p);
                if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) AddFolder(p);
            }
        }
        DragFinish(drop);
        SettingsResize();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) DestroyWindow(h);
        return 0;
    case WM_DPICHANGED: {
        RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        SettingsResize();
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_settings = nullptr;
        W.hot = W.drag = -1;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void ApplyDarkTitle(HWND h)
{
    BOOL dark = CurrentTheme().dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(h, 19, &dark, sizeof(dark));
}

void OpenSettingsWindow()
{
    W.rules = Settings::Folders();
    if (g_settings) {
        ShowWindow(g_settings, SW_RESTORE);
        SetForegroundWindow(g_settings);
        SettingsResize();
        return;
    }
    HWND owner = FindMpcMain();
    g_settings = CreateWindowExW(0, kSettingsClass, S().settingsTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 400, 300, owner, nullptr, g_inst, nullptr);
    if (!g_settings) return;
    ApplyDarkTitle(g_settings);
    DragAcceptFiles(g_settings, TRUE);
    W.scrollY = 0;
    SettingsResize();
    // centre over the player
    RECT wr, orc;
    GetWindowRect(g_settings, &wr);
    if (owner && GetWindowRect(owner, &orc)) {
        int x = orc.left + ((orc.right - orc.left) - (wr.right - wr.left)) / 2;
        int y = orc.top + ((orc.bottom - orc.top) - (wr.bottom - wr.top)) / 2;
        SetWindowPos(g_settings, nullptr, std::max<int>(x, orc.left), std::max<int>(y, orc.top), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    ShowWindow(g_settings, SW_SHOW);
    SetForegroundWindow(g_settings);
}

void RefreshAll()
{
    if (g_settings) SettingsResize();
}

// ================================================================ UI thread
unsigned g_tick = 0;

LRESULT CALLBACK MsgProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        PopupTick();
        if (++g_tick % 6 == 0) {
            if (auto s = GetActiveSession())
                if (s->RefreshMainTrack()) RefreshAll();
        }
        return 0;
    case WM_TM_REFRESH: {
        auto s = GetActiveSession();
        if (g_dbgSettings && !g_dbgSettingsDone && s) {
            g_dbgSettingsDone = true;
            OpenSettingsWindow();
        }
        if (P.visible) {
            if (!s || s != P.ses || !s->Mixing()) PopupHide();
            else PopupRender();
        }
        RefreshAll();
        return 0;
    }
    case WM_TM_OPEN:
        OpenSettingsWindow();
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

DWORD WINAPI UiThread(LPVOID)
{
    // keep the DLL loaded for as long as this thread lives
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&UiThread, &self);
    g_inst = self;
    wchar_t dbg[64] = L"";
    if (GetEnvironmentVariableW(L"TRACKMIXER_DEBUG_UI", dbg, 64)) {
        g_dbgPopup = wcsstr(dbg, L"popup") != nullptr;
        g_dbgSettings = wcsstr(dbg, L"settings") != nullptr;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    GdiplusStartup(&token, &gsi, nullptr);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = MsgProc;
    wc.lpszClassName = kMsgClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = PopupProc;
    wc.lpszClassName = kPopupClass;
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = SettingsProc;
    wc.lpszClassName = kSettingsClass;
    wc.style = CS_DBLCLKS;
    RegisterClassExW(&wc);

    g_msg = CreateWindowExW(0, kMsgClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_inst, nullptr);
    g_popup = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kPopupClass, L"", WS_POPUP, 0, 0, 1, 1,
                              nullptr, nullptr, g_inst, nullptr);
    SetTimer(g_msg, 1, 50, nullptr);
    SetEvent(g_ready);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}

} // namespace

namespace Ui {

void FilterCreated()
{
    std::call_once(g_once, [] {
        g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE th = CreateThread(nullptr, 0, UiThread, nullptr, 0, nullptr);
        if (th) {
            WaitForSingleObject(g_ready, 3000);
            CloseHandle(th);
        }
    });
}

void SessionChanged()
{
    if (g_msg) PostMessageW(g_msg, WM_TM_REFRESH, 0, 0);
}

void OpenSettings()
{
    if (g_msg) PostMessageW(g_msg, WM_TM_OPEN, 0, 0);
}

} // namespace Ui
