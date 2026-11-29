#include "Plugin.h"
#include "Dsp.h"
#include "public.sdk/source/common/pluginview.h"
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cstring>
#include <cwchar>

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace Gdiplus;

namespace click {
namespace {

constexpr int width = 600, height = 232;
constexpr wchar_t windowClass[] = L"ClickTamerEditor_2C771D4E";
const ViewRect initialRect(0, 0, width, height);
const Color background(19, 23, 24), panel(27, 33, 34), stroke(51, 62, 61);
const Color ink(234, 239, 232), muted(156, 173, 168), accent(181, 234, 135);
constexpr std::array<unsigned, 7> order { emphasis, threshold, frequency, output, shape, oversampling, bypass };
constexpr std::array<const wchar_t*, 4> names { L"Emphasis", L"Threshold", L"Shelf frequency", L"Output" };

void label(Graphics& canvas, const wchar_t* value, float x, float y, float w, float h,
           float size, Color color, bool bold = false, bool centered = false)
{
    Font font(L"Segoe UI", size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(centered ? StringAlignmentCenter : StringAlignmentNear);
    format.SetLineAlignment(StringAlignmentCenter);
    canvas.DrawString(value, -1, &font, RectF(x, y, w, h), &format, &brush);
}

void rounded(Graphics& canvas, float x, float y, float w, float h, float r, Color fill, Color edge)
{
    GraphicsPath path;
    path.AddArc(x, y, r, r, 180.f, 90.f);
    path.AddArc(x + w - r, y, r, r, 270.f, 90.f);
    path.AddArc(x + w - r, y + h - r, r, r, 0.f, 90.f);
    path.AddArc(x, y + h - r, r, r, 90.f, 90.f);
    path.CloseFigure();
    SolidBrush brush(fill);
    Pen pen(edge);
    canvas.FillPath(&brush, &path);
    canvas.DrawPath(&pen, &path);
}

class Editor final : public CPluginView {
public:
    explicit Editor(Controller* owner) : CPluginView(&initialRect), controller(owner) {}
    ~Editor() override { close(); }

    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override
    {
        return type && std::strcmp(type, kPlatformTypeHWND) == 0 ? kResultTrue : kResultFalse;
    }

    tresult PLUGIN_API attached(void* parent, FIDString type) override
    {
        if (!parent || window || isPlatformTypeSupported(type) != kResultTrue)
            return kResultFalse;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           windowClass, &instance);
        if (!instance)
            return kResultFalse;
        WNDCLASSW wc {};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = dispatch;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = windowClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return kResultFalse;
        GdiplusStartupInput startup;
        if (GdiplusStartup(&graphicsToken, &startup, nullptr) != Ok)
            return kResultFalse;
        window = CreateWindowExW(0, windowClass, L"Click Tamer", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 0, 0, rect.getWidth(), rect.getHeight(), static_cast<HWND>(parent),
                                 nullptr, instance, this);
        if (!window) {
            close();
            return kResultFalse;
        }
        SetTimer(window, 1, 40, nullptr);
        return CPluginView::attached(parent, type);
    }

    tresult PLUGIN_API removed() override
    {
        close();
        return CPluginView::removed();
    }

    tresult PLUGIN_API onSize(ViewRect* size) override
    {
        if (!size || size->getWidth() <= 0 || size->getHeight() <= 0)
            return kInvalidArgument;
        if (window)
            SetWindowPos(window, nullptr, 0, 0, size->getWidth(), size->getHeight(),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return CPluginView::onSize(size);
    }

private:
    static LRESULT CALLBACK dispatch(HWND hwnd, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_NCCREATE) {
            auto* editor = static_cast<Editor*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(editor));
            editor->window = hwnd;
        }
        auto* editor = reinterpret_cast<Editor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return editor ? editor->handle(hwnd, message, w, l) : DefWindowProcW(hwnd, message, w, l);
    }

    LRESULT handle(HWND hwnd, UINT message, WPARAM w, LPARAM l)
    {
        switch (message) {
            case WM_PAINT: {
                PAINTSTRUCT paint;
                HDC dc = BeginPaint(hwnd, &paint);
                draw(dc);
                EndPaint(hwnd, &paint);
                return 0;
            }
            case WM_PRINTCLIENT:
                draw(reinterpret_cast<HDC>(w));
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_TIMER:
                for (unsigned id = 0; id < parameterCount; ++id) {
                    if (displayed[id] != controller->getParamNormalized(id)) {
                        invalidate();
                        break;
                    }
                }
                return 0;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK: {
                const int id = hit(GET_X_LPARAM(l), GET_Y_LPARAM(l));
                if (id < 0)
                    return 0;
                SetFocus(hwnd);
                focused = id;
                if (id == bypass) {
                    if (message == WM_LBUTTONDOWN)
                        edit(id, 1.0 - controller->getParamNormalized(id));
                } else if (id == shape || id == oversampling) {
                    if (message == WM_LBUTTONDOWN) {
                        const double x = logicalX(GET_X_LPARAM(l));
                        const int step = id == shape ? (x < 147 ? 0 : 1)
                            : std::clamp(static_cast<int>((x - 303) / 56), 0, 2);
                        edit(id, step / (id == shape ? 1.0 : 2.0));
                    }
                } else if (message == WM_LBUTTONDBLCLK) {
                    edit(id, defaults[id]);
                } else {
                    dragging = id;
                    lastY = GET_Y_LPARAM(l);
                    dragValue = controller->getParamNormalized(id);
                    controller->beginEdit(id);
                    SetCapture(hwnd);
                }
                invalidate();
                return 0;
            }
            case WM_MOUSEMOVE:
                if (dragging >= 0) {
                    const int y = GET_Y_LPARAM(l);
                    const double range = (w & MK_SHIFT ? 900.0 : 160.0) * verticalScale();
                    dragValue = std::clamp(dragValue + (lastY - y) / range, 0.0, 1.0);
                    lastY = y;
                    setValue(dragging, dragValue);
                }
                return 0;
            case WM_LBUTTONUP:
                endDrag();
                if (GetCapture() == hwnd)
                    ReleaseCapture();
                return 0;
            case WM_CAPTURECHANGED:
                endDrag();
                return 0;
            case WM_MOUSEWHEEL: {
                POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
                ScreenToClient(hwnd, &point);
                const int id = hit(point.x, point.y);
                if (id >= 0 && id <= output) {
                    const double increment = GET_KEYSTATE_WPARAM(w) & MK_SHIFT ? 0.003 : 0.02;
                    edit(id, controller->getParamNormalized(id) + increment * GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
                    return 0;
                }
                break;
            }
            case WM_GETDLGCODE:
                return DLGC_WANTARROWS | DLGC_WANTTAB;
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
                invalidate();
                return 0;
            case WM_KEYDOWN:
                if (w == VK_TAB) {
                    const auto it = std::find(order.begin(), order.end(), focused);
                    const int index = static_cast<int>(it - order.begin());
                    const int count = static_cast<int>(order.size());
                    const int next = (index + (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1)) % count;
                    focused = static_cast<int>(order[next]);
                    invalidate();
                    return 0;
                }
                if (focused == bypass && (w == VK_SPACE || w == VK_RETURN)) {
                    edit(bypass, 1.0 - controller->getParamNormalized(bypass));
                    return 0;
                }
                if (focused >= 0 && focused != bypass) {
                    if (w == VK_UP || w == VK_DOWN || w == VK_LEFT || w == VK_RIGHT) {
                        const double direction = w == VK_UP || w == VK_RIGHT ? 1.0 : -1.0;
                        const double step = focused == shape ? 1.0 : focused == oversampling ? 0.5 : 0.01;
                        edit(focused, controller->getParamNormalized(focused) + direction * step);
                        return 0;
                    }
                    if (w == VK_HOME) {
                        edit(focused, defaults[focused]);
                        return 0;
                    }
                }
                break;
            case WM_NCDESTROY:
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                window = nullptr;
                break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    double verticalScale() const
    {
        RECT area {};
        GetClientRect(window, &area);
        return std::max(1L, area.bottom) / static_cast<double>(height);
    }

    int hit(int x, int y) const
    {
        const double px = logicalX(x);
        const double py = y / verticalScale();
        if (py >= 179 && py <= 211) {
            if (px >= 86 && px <= 208)
                return shape;
            if (px >= 303 && px <= 471)
                return oversampling;
            if (px >= 490 && px <= 572)
                return bypass;
        }
        if (py >= 20 && py <= 162) {
            for (int i = 0; i < 4; ++i) {
                if (px >= 28 + i * 138 && px <= 158 + i * 138)
                    return order[i];
            }
        }
        return -1;
    }

    double logicalX(int x) const
    {
        RECT bounds {};
        GetClientRect(window, &bounds);
        return x * static_cast<double>(width) / std::max(1L, bounds.right);
    }

    void setValue(int id, double n)
    {
        n = std::clamp(n, 0.0, 1.0);
        controller->setParamNormalized(id, n);
        controller->performEdit(id, n);
        invalidate();
    }

    void edit(int id, double n)
    {
        controller->beginEdit(id);
        setValue(id, n);
        controller->endEdit(id);
    }

    void endDrag()
    {
        if (dragging >= 0) {
            controller->endEdit(dragging);
            dragging = -1;
        }
    }

    void close()
    {
        endDrag();
        if (window) {
            KillTimer(window, 1);
            DestroyWindow(window);
        }
        if (instance) {
            UnregisterClassW(windowClass, instance);
            instance = nullptr;
        }
        if (graphicsToken) {
            GdiplusShutdown(graphicsToken);
            graphicsToken = 0;
        }
    }

    void invalidate() const
    {
        if (window)
            InvalidateRect(window, nullptr, FALSE);
    }

    void segmented(Graphics& canvas, unsigned id, const wchar_t* const* labels, int count,
                   float x, float cell, bool hasFocus)
    {
        constexpr float y = 179, h = 31;
        rounded(canvas, x, y, cell * count, h, 14, panel, hasFocus && focused == id ? accent : stroke);
        const int selected = static_cast<int>(std::lround(displayed[id] * (count - 1)));
        for (int i = 0; i < count; ++i) {
            if (i == selected)
                rounded(canvas, x + i * cell + 3, y + 3, cell - 6, h - 6, 10, Color(53, 69, 49),
                        Color(53, 69, 49));
            label(canvas, labels[i], x + i * cell, y, cell, h, 13, i == selected ? accent : muted,
                  i == selected, true);
        }
    }

    void draw(HDC dc)
    {
        RECT area {};
        GetClientRect(window, &area);
        if (area.right <= 0 || area.bottom <= 0)
            return;
        for (unsigned id = 0; id < parameterCount; ++id)
            displayed[id] = controller->getParamNormalized(id);
        Bitmap buffer(area.right, area.bottom, PixelFormat32bppPARGB);
        Graphics canvas(&buffer);
        canvas.Clear(background);
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        canvas.ScaleTransform(area.right / static_cast<float>(width), area.bottom / static_cast<float>(height));

        const bool off = displayed[bypass] >= 0.5;
        const bool hasFocus = GetFocus() == window;
        for (int i = 0; i < 4; ++i) {
            const unsigned id = order[i];
            const float x = 28.f + 138.f * i;
            rounded(canvas, x, 20, 130, 142, 20, panel,
                    hasFocus && focused == static_cast<int>(id) ? accent : stroke);
            const RectF ring(x + 32, 34, 66, 66);
            Pen track(stroke, 5.f), active(off ? muted : accent, 5.f);
            track.SetStartCap(LineCapRound);
            track.SetEndCap(LineCapRound);
            active.SetStartCap(LineCapRound);
            active.SetEndCap(LineCapRound);
            canvas.DrawArc(&track, ring, 135.f, 270.f);
            const auto n = static_cast<float>(displayed[id]);
            if (n > 0.f)
                canvas.DrawArc(&active, ring, 135.f, n * 270.f);
            const double theta = (135.f + n * 270.f) * pi / 180.0;
            Pen pointer(ink, 2.f);
            const float cx = x + 65.f, cy = 67.f;
            const float cosTheta = static_cast<float>(std::cos(theta));
            const float sinTheta = static_cast<float>(std::sin(theta));
            canvas.DrawLine(&pointer, cx + 16 * cosTheta, cy + 16 * sinTheta,
                            cx + 24 * cosTheta, cy + 24 * sinTheta);
            wchar_t value[32] {};
            const double p = plain(id, n);
            if (id == frequency)
                swprintf_s(value, L"%.2f kHz", p / 1000.0);
            else if (id == threshold)
                swprintf_s(value, L"%.1f dBFS", p);
            else
                swprintf_s(value, L"%+.1f dB", p);
            label(canvas, value, x, 107, 130, 23, 16, ink, true, true);
            label(canvas, names[i], x, 132, 130, 22, 13, muted, false, true);
        }
        const wchar_t* const shapes[] { L"Soft", L"Hard" };
        const wchar_t* const modes[] { L"Off", L"2×", L"4×" };
        label(canvas, L"Clip", 27, 179, 59, 31, 12, muted);
        segmented(canvas, shape, shapes, 2, 86, 61, hasFocus);
        label(canvas, L"Oversampling", 218, 179, 84, 31, 12, muted);
        segmented(canvas, oversampling, modes, 3, 303, 56, hasFocus);
        rounded(canvas, 490, 179, 82, 31, 14, off ? Color(53, 49, 39) : panel,
                hasFocus && focused == bypass ? accent : stroke);
        label(canvas, off ? L"Bypassed" : L"Bypass", 490, 179, 82, 31, 13,
              off ? Color(250, 202, 123) : ink, true, true);
        Graphics target(dc);
        target.DrawImage(&buffer, 0, 0, area.right, area.bottom);
    }

    IPtr<Controller> controller;
    HMODULE instance = nullptr;
    HWND window = nullptr;
    ULONG_PTR graphicsToken = 0;
    std::array<double, parameterCount> displayed {};
    int focused = emphasis, dragging = -1, lastY = 0;
    double dragValue = 0.0;
};

} // namespace

IPlugView* PLUGIN_API Controller::createView(FIDString type)
{
    return type && std::strcmp(type, ViewType::kEditor) == 0 ? new Editor(this) : nullptr;
}

} // namespace click
