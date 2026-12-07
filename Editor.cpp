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

constexpr int width = 600, height = 582;
constexpr wchar_t windowClass[] = L"ClickTamerEditor_2C771D4E";
const ViewRect initialRect(0, 0, width, height);
const Color chassis(32, 42, 42), rail(35, 47, 48), railEdge(74, 88, 87);
const Color paper(237, 231, 214), ink(37, 52, 51), muted(168, 187, 181);
const Color accent(1, 103, 90), mint(158, 237, 215), amber(248, 199, 131);
enum class ClipLight { off, green, yellow, amber, red };
const Color clipLightColors[] {{33, 46, 44}, {76, 224, 129}, {245, 222, 83}, {255, 163, 75}, {244, 91, 81}};
const double yellowReduction = 1.0 - gain(-1.0);
const double amberReduction = 1.0 - gain(-3.0);
const double redReduction = 1.0 - gain(-6.0);
constexpr ULONGLONG clipLightHoldMs = 160;

ClipLight clipLightFor(double reduction)
{
    if (reduction >= redReduction) return ClipLight::red;
    if (reduction >= amberReduction) return ClipLight::amber;
    if (reduction >= yellowReduction) return ClipLight::yellow;
    return reduction > 0.0 ? ClipLight::green : ClipLight::off;
}
constexpr std::array<unsigned, 16> order {
    threshold, output, shape, oversampling, bypass, emphasisOn,
    aType, aFreq, aGain, aQ, bType, bFreq, bGain, bQ, hpFreq, lpFreq
};
constexpr std::array<const wchar_t*, 2> names { L"Threshold", L"Output" };
constexpr std::array<float, 2> knobCenters {162.f, 438.f};
constexpr std::array<const wchar_t*, 4> typeNames {L"Off", L"Low shelf", L"Bell", L"High shelf"};
constexpr float modeRow = 211, responseTop = 248;
constexpr float plotLeft = 55, plotTop = responseTop + 48, plotWidth = 509, plotHeight = 151;
constexpr int plotRangeDb = static_cast<int>(2 * bandGainLimitDb);
constexpr float bandRow = responseTop + 222, controlHeight = 30;
constexpr float cutTop = responseTop + 263, cutCenterY = cutTop + 29;
const RectF emphasisSwitch(113, responseTop + 9, 52, 25);
struct CutKnob { Parameter id; float x; const wchar_t* name; };
constexpr CutKnob cutKnobs[] {{hpFreq, 162, L"High-pass"}, {lpFreq, 438, L"Low-pass"}};

bool stepped(unsigned id)
{
    return id == shape || id == oversampling || id == bypass ||
           id == aType || id == bType || id == emphasisOn;
}

struct ControlBox { Parameter id; float x, y, width; };
constexpr std::array<ControlBox, 8> eqBoxes {{
    {aType, 49, bandRow, 83}, {aFreq, 137, bandRow, 56}, {aGain, 198, bandRow, 47}, {aQ, 250, bandRow, 46},
    {bType, 328, bandRow, 83}, {bFreq, 416, bandRow, 56}, {bGain, 477, bandRow, 47}, {bQ, 529, bandRow, 46}
}};

void label(Graphics& canvas, const wchar_t* value, float x, float y, float w, float h,
           float size, Color color, bool bold = false, bool centered = false,
           const wchar_t* family = L"Segoe UI")
{
    Font font(family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(centered ? StringAlignmentCenter : StringAlignmentNear);
    format.SetLineAlignment(StringAlignmentCenter);
    canvas.DrawString(value, -1, &font, RectF(x, y, w, h), &format, &brush);
}

void roundedPath(GraphicsPath& path, float x, float y, float w, float h, float r)
{
    path.AddArc(x, y, r, r, 180.f, 90.f);
    path.AddArc(x + w - r, y, r, r, 270.f, 90.f);
    path.AddArc(x + w - r, y + h - r, r, r, 0.f, 90.f);
    path.AddArc(x, y + h - r, r, r, 90.f, 90.f);
    path.CloseFigure();
}

void rounded(Graphics& canvas, float x, float y, float w, float h, float r, Color fill, Color edge)
{
    GraphicsPath path;
    roundedPath(path, x, y, w, h, r);
    SolidBrush brush(fill);
    Pen pen(edge);
    canvas.FillPath(&brush, &path);
    canvas.DrawPath(&pen, &path);
}

void finish(Graphics& canvas, RectF box, float radius, Color top, Color bottom, Color edge)
{
    GraphicsPath path;
    roundedPath(path, box.X, box.Y, box.Width, box.Height, radius);
    LinearGradientBrush fill(box, top, bottom, LinearGradientModeVertical);
    Pen rim(edge);
    canvas.FillPath(&fill, &path);
    canvas.DrawPath(&rim, &path);
}

PointF radial(float cx, float cy, float radius, double angle)
{
    return {cx + radius * static_cast<float>(std::cos(angle)),
            cy + radius * static_cast<float>(std::sin(angle))};
}

void knob(Graphics& canvas, float cx, float cy, float value, bool focused, bool bypassed,
          Color activeTrack = accent)
{
    const Color markings(103, 116, 105), rimDark(22, 30, 31);
    const Color position = bypassed ? markings : activeTrack;
    const RectF dial(cx - 46, cy - 46, 92, 92);
    const auto radians = [](double degrees) { return degrees * pi / 180.0; };

    Pen track(Color(157, 164, 146), 1.15f), travel(position, 2.2f);
    canvas.DrawArc(&track, dial, 135.f, 270.f);
    if (value > 0.f)
        canvas.DrawArc(&travel, dial, 135.f, value * 270.f);
    for (int tick = 0; tick <= 12; ++tick) {
        const double angle = radians(135.0 + tick * 22.5);
        const bool major = tick % 3 == 0;
        Pen mark(tick / 12.f <= value ? position : markings, major ? 1.55f : 0.8f);
        canvas.DrawLine(&mark, radial(cx, cy, major ? 44.f : 46.f, angle),
                        radial(cx, cy, major ? 51.f : 49.f, angle));
    }

    // A fixed light source catches the edge while the ribs and marker rotate.
    const SolidBrush shadow(Color(52, 24, 36, 35)), shadowCore(Color(79, 24, 31, 30));
    canvas.FillEllipse(&shadow, cx - 40, cy - 34, 80.f, 80.f);
    canvas.FillEllipse(&shadowCore, cx - 37, cy - 34, 74.f, 75.f);
    const RectF skirt(cx - 36, cy - 36, 72, 72);
    LinearGradientBrush skirtFill(skirt, Color(88, 107, 103), rimDark, 105.f);
    canvas.FillEllipse(&skirtFill, skirt);
    const double angle = radians(135.0 + value * 270.f);
    Pen cut(Color(18, 25, 26), 0.95f), lip(Color(120, 148, 145, 134), 0.75f);
    for (int rib = 0; rib < 54; ++rib) {
        const double groove = angle + 2 * pi * rib / 54;
        canvas.DrawLine(&cut, radial(cx, cy, 31.f, groove), radial(cx, cy, 35.8f, groove));
        if (std::cos(groove + 2.2) > 0.02)
            canvas.DrawLine(&lip, radial(cx, cy, 31.4f, groove + 0.024),
                            radial(cx, cy, 35.5f, groove + 0.024));
    }

    Pen rim(rimDark, 1.1f), bevel(Color(114, 132, 125), 1.15f);
    canvas.DrawEllipse(&rim, skirt);
    const RectF top(cx - 30.5f, cy - 30.5f, 61, 61);
    LinearGradientBrush cap(top, Color(99, 119, 116), Color(31, 44, 47), 112.f);
    const Color stops[] {Color(110, 130, 126), Color(64, 83, 83),
                         Color(43, 62, 64), Color(61, 75, 74)};
    const REAL stopsAt[] {0.f, 0.34f, 0.8f, 1.f};
    cap.SetInterpolationColors(stops, stopsAt, 4);
    canvas.FillEllipse(&cap, top);
    canvas.DrawEllipse(&rim, top);
    canvas.DrawArc(&bevel, RectF(cx - 29.5f, cy - 29.5f, 59, 59), 190.f, 155.f);
    for (int i = 0; i < 5; ++i) {
        const float radius = 23.5f + i * 1.1f;
        Pen machined(Color(23 - i * 3, 216, 231, 220), 0.65f);
        canvas.DrawEllipse(&machined, cx - radius, cy - radius, radius * 2, radius * 2);
    }
    Pen indicatorShadow(Color(190, 16, 24, 25), 5.4f), indicator(bypassed ? paper : mint, 3.1f);
    indicator.SetStartCap(LineCapRound);
    indicator.SetEndCap(LineCapRound);
    indicatorShadow.SetStartCap(LineCapRound);
    indicatorShadow.SetEndCap(LineCapRound);
    canvas.DrawLine(&indicatorShadow, radial(cx, cy, 16.f, angle), radial(cx, cy, 28.f, angle));
    canvas.DrawLine(&indicator, radial(cx, cy, 16.f, angle), radial(cx, cy, 28.f, angle));
    if (focused) {
        Pen keyFocus(accent, 1.4f);
        keyFocus.SetDashStyle(DashStyleDot);
        canvas.DrawEllipse(&keyFocus, cx - 54, cy - 54, 108.f, 108.f);
    }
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
        controller->pollClipReduction();
        clipLight = ClipLight::off;
        clipLightHeldUntil = 0;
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
                updateClipLight();
                if (displayRate != controller->curveSampleRate())
                    invalidate();
                for (unsigned id = 0; id < parameterCount; ++id) {
                    if (displayed[id] != controller->getParamNormalized(id)) {
                        invalidate();
                        break;
                    }
                }
                return 0;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK: {
                const int mouseX = GET_X_LPARAM(l), mouseY = GET_Y_LPARAM(l);
                const int graphBand = hitBand(logicalX(mouseX), mouseY / verticalScale());
                if (graphBand >= 0) {
                    SetFocus(hwnd);
                    const auto band = bands[graphBand];
                    focused = band.gain;
                    if (message == WM_LBUTTONDBLCLK) {
                        edit(band.gain, normalized(band.gain, 0.0));
                    } else {
                        draggedBand = graphBand;
                        grabX = logicalX(mouseX);
                        grabY = mouseY / verticalScale();
                        grabFrequency = controller->getParamNormalized(band.frequency);
                        grabGain = controller->getParamNormalized(band.gain);
                        controller->beginEdit(band.frequency);
                        controller->beginEdit(band.gain);
                        SetCapture(hwnd);
                    }
                    invalidate();
                    return 0;
                }
                const int id = hit(mouseX, mouseY);
                if (id < 0)
                    return 0;
                SetFocus(hwnd);
                focused = id;
                if (id == bypass || id == emphasisOn) {
                    if (message == WM_LBUTTONDOWN)
                        edit(id, 1.0 - controller->getParamNormalized(id));
                } else if (id == aType || id == bType) {
                    if (message == WM_LBUTTONDOWN)
                        chooseBandType(hwnd, id);
                } else if (id == shape || id == oversampling) {
                    if (message == WM_LBUTTONDOWN) {
                        const double x = logicalX(mouseX);
                        if (id == oversampling)
                            edit(id, std::clamp(static_cast<int>((x - 303) / 56), 0, 2) / 2.0);
                        else
                            edit(id, x >= 147 ? 1.0 : 0.0);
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
                if (draggedBand >= 0) {
                    const auto band = bands[draggedBand];
                    const double x = logicalX(GET_X_LPARAM(l)), y = GET_Y_LPARAM(l) / verticalScale();
                    const double fine = (w & MK_SHIFT) ? 0.2 : 1.0;
                    const bool bell = bandType(controller->getParamNormalized(band.type)) == BandType::bell;
                    setValue(band.frequency, grabFrequency + (x - grabX) * fine / plotWidth);
                    setValue(band.gain, grabGain + (grabY - y) * fine / plotHeight * (bell ? 2.0 : 4.0));
                } else if (dragging >= 0) {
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
                if (id >= 0 && !stepped(id)) {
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
                    focusNext(GetKeyState(VK_SHIFT) < 0);
                    invalidate();
                    return 0;
                }
                if (focused >= 0 && stepped(focused) && (w == VK_SPACE || w == VK_RETURN)) {
                    const int steps = choiceSteps(focused);
                    const int next = (static_cast<int>(std::lround(controller->getParamNormalized(focused) * steps)) + 1)
                        % (steps + 1);
                    edit(focused, next / static_cast<double>(steps));
                    return 0;
                }
                if (focused >= 0 && enabled(focused)) {
                    if (w == VK_UP || w == VK_DOWN || w == VK_LEFT || w == VK_RIGHT) {
                        const double direction = w == VK_UP || w == VK_RIGHT ? 1.0 : -1.0;
                        const double step = stepped(focused) ? 1.0 / choiceSteps(focused) : 0.01;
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
        if (emphasisSwitch.Contains(static_cast<float>(px), static_cast<float>(py)))
            return emphasisOn;
        for (const auto& cut : cutKnobs)
            if (std::hypot(px - cut.x, py - cutCenterY) <= 24)
                return cut.id;
        for (const auto& box : eqBoxes) {
            if (px >= box.x && px <= box.x + box.width && py >= box.y && py <= box.y + controlHeight)
                return enabled(box.id) ? static_cast<int>(box.id) : -1;
        }
        if (py >= modeRow && py <= modeRow + 31) {
            if (px >= 86 && px <= 208)
                return shape;
            if (px >= 303 && px <= 471)
                return oversampling;
            if (px >= 490 && px <= 572)
                return bypass;
        }
        if (py >= 20 && py <= 162) {
            for (unsigned i = 0; i < knobCenters.size(); ++i)
                if (std::abs(px - knobCenters[i]) <= 65)
                    return order[i];
        }
        return -1;
    }

    bool enabled(unsigned id) const
    {
        if (id >= aType && id <= bQ) {
            if (controller->getParamNormalized(emphasisOn) < 0.5)
                return false;
            const auto ids = bands[id >= bType ? 1 : 0];
            const auto type = bandType(controller->getParamNormalized(ids.type));
            if (id == ids.type) return true;
            if (id == ids.q) return type == BandType::bell;
            return type != BandType::off;
        }
        return true;
    }

    static int choiceSteps(unsigned id) { return id == oversampling ? 2 : id == aType || id == bType ? 3 : 1; }

    void focusNext(bool reverse)
    {
        std::array<unsigned, order.size()> nav {};
        unsigned count = 0;
        for (const auto id : order)
            if (enabled(id))
                nav[count++] = id;
        const auto end = nav.begin() + count;
        const auto it = std::find(nav.begin(), end, focused);
        if (it == end)
            focused = nav[reverse ? count - 1 : 0];
        else
            focused = nav[(static_cast<unsigned>(it - nav.begin()) + (reverse ? count - 1 : 1)) % count];
    }

    void chooseBandType(HWND hwnd, unsigned id)
    {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const auto selected = static_cast<unsigned>(bandType(controller->getParamNormalized(id)));
        for (unsigned i = 0; i < typeNames.size(); ++i)
            AppendMenuW(menu, MF_STRING | (i == selected ? MF_CHECKED : MF_UNCHECKED), i + 1, typeNames[i]);
        POINT cursor {};
        GetCursorPos(&cursor);
        const unsigned result = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, cursor.x, cursor.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        if (result > 0 && result <= typeNames.size())
            edit(id, (result - 1) / 3.0);
    }

    PointF bandPoint(unsigned index) const
    {
        const auto ids = bands[index];
        const double frequency = controller->getParamNormalized(ids.frequency);
        const double gain = plain(ids.gain, controller->getParamNormalized(ids.gain));
        const bool bell = bandType(controller->getParamNormalized(ids.type)) == BandType::bell;
        return {plotLeft + plotWidth * static_cast<float>(frequency),
                plotY(bell ? gain : gain * 0.5)};
    }

    int hitBand(double x, double y) const
    {
        int nearest = -1;
        double distance = 13.0;
        for (unsigned i = 0; i < bands.size(); ++i) {
            if (!enabled(bands[i].gain)) continue;
            const auto p = bandPoint(i);
            const double candidate = std::hypot(x - p.X, y - p.Y);
            if (candidate < distance) {
                nearest = static_cast<int>(i);
                distance = candidate;
            }
        }
        return nearest;
    }

    static float plotY(double db)
    {
        const auto bounded = std::clamp(db, -double(plotRangeDb), double(plotRangeDb));
        return plotTop + plotHeight * static_cast<float>((plotRangeDb - bounded) / (2 * plotRangeDb));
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
        if (draggedBand >= 0) {
            const auto band = bands[draggedBand];
            controller->endEdit(band.frequency);
            controller->endEdit(band.gain);
            draggedBand = -1;
        }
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

    void updateClipLight()
    {
        const auto now = GetTickCount64();
        const auto next = clipLightFor(controller->pollClipReduction());
        const auto old = clipLight;
        if (controller->getParamNormalized(bypass) >= 0.5)
            clipLight = ClipLight::off;
        else if (next >= clipLight || now >= clipLightHeldUntil) {
            clipLight = next;
            clipLightHeldUntil = now + clipLightHoldMs;
        }
        if (clipLight != old)
            invalidate();
    }

    void drawClipLight(Graphics& canvas, bool off) const
    {
        constexpr float x = width / 2.f, y = 178;
        const auto state = off ? ClipLight::off : clipLight;
        const auto color = clipLightColors[static_cast<unsigned>(state)];
        if (state != ClipLight::off) {
            SolidBrush glow(Color(65, color.GetR(), color.GetG(), color.GetB()));
            canvas.FillEllipse(&glow, x - 11, y - 11, 22.f, 22.f);
        }
        SolidBrush bezel(ink), led(color);
        canvas.FillEllipse(&bezel, x - 8, y - 8, 16.f, 16.f);
        canvas.FillEllipse(&led, x - 6, y - 6, 12.f, 12.f);
    }

    void segmented(Graphics& canvas, unsigned id, const wchar_t* const* labels, int count,
                   float x, float cell, bool hasFocus, bool bypassed)
    {
        constexpr float y = modeRow, h = 31;
        rounded(canvas, x, y, cell * count, h, 9, Color(25, 36, 37),
                hasFocus && focused == id ? mint : railEdge);
        const int selected = static_cast<int>(std::lround(displayed[id] * (count - 1)));
        for (int i = 0; i < count; ++i) {
            if (i == selected) {
                const RectF button(x + i * cell + 3, y + 3, cell - 6, h - 6);
                finish(canvas, button, 6, bypassed ? Color(95, 104, 101) : Color(128, 214, 194),
                       bypassed ? Color(70, 83, 80) : Color(95, 183, 166),
                       bypassed ? railEdge : Color(168, 234, 214));
            }
            label(canvas, labels[i], x + i * cell, y, cell, h, 13,
                  i == selected ? (bypassed ? paper : Color(16, 42, 38)) : muted,
                  i == selected, true);
        }
    }

    void drawResponse(Graphics& canvas, bool hasFocus, bool off)
    {
        constexpr float areaX = 16, areaWidth = 568;
        const Color graphEdge(76, 104, 99), shadow(152, 126, 91);
        const Color cutsInk(173, 201, 241);
        const bool emphasisActive = displayed[emphasisOn] >= 0.5;
        const bool highPass = cutEnabled(hpFreq, displayed[hpFreq]);
        const bool lowPass = cutEnabled(lpFreq, displayed[lpFreq]);
        const bool showCuts = highPass || lowPass;
        finish(canvas, RectF(areaX, responseTop, areaWidth, 259), 9, Color(41, 56, 56), Color(29, 43, 45), railEdge);
        label(canvas, L"Emphasis", 27, responseTop + 6, 86, 31, 15, paper, true);
        const bool switchLit = emphasisActive && !off;
        rounded(canvas, emphasisSwitch.X, emphasisSwitch.Y, emphasisSwitch.Width, emphasisSwitch.Height,
                8, switchLit ? Color(128, 214, 194) : Color(23, 36, 38),
                hasFocus && focused == emphasisOn ? mint : railEdge);
        label(canvas, emphasisActive ? L"On" : L"Off", emphasisSwitch.X, emphasisSwitch.Y,
              emphasisSwitch.Width, emphasisSwitch.Height, 12, switchLit ? ink : paper, true, true);

        const RectF plot(plotLeft, plotTop, plotWidth, plotHeight);
        SolidBrush gridBack(Color(21, 33, 35));
        canvas.FillRectangle(&gridBack, plot);
        Pen grid(Color(48, 67, 69), 1.0f), zero(Color(86, 112, 108), 1.25f);
        for (int db = -plotRangeDb; db <= plotRangeDb; db += 12) {
            const float y = plotY(db);
            canvas.DrawLine(db == 0 ? &zero : &grid, plotLeft, y, plotLeft + plotWidth, y);
            wchar_t tick[16] {};
            if (db == 0) swprintf_s(tick, L"0 dB");
            else swprintf_s(tick, L"%+d", db);
            label(canvas, tick, 21, y - 8, 32, 16, 10, muted, false, true);
        }
        struct FrequencyTick { double hz; const wchar_t* label; };
        constexpr FrequencyTick ticks[] {{20,L"20"}, {50,L"50"}, {100,L"100"}, {200,L"200"},
            {500,L"500"}, {1000,L"1k"}, {2000,L"2k"}, {5000,L"5k"}, {10000,L"10k"}, {20000,L"20k"}};
        for (const auto& tick : ticks) {
            const float x = plotLeft + plotWidth * static_cast<float>(toLog(tick.hz, 20, 20000));
            canvas.DrawLine(&grid, x, plotTop, x, plotTop + plotHeight);
            label(canvas, tick.label, x - 21, plotTop + plotHeight + 1, 42, 18, 10, muted, false, true);
        }
        const auto filters = emphasisFilters(displayRate, modeFor(displayed[oversampling]), displayed);
        const auto cuts = cutFilters(displayRate, displayed);
        std::array<PointF, 321> before, after, cutsLine;
        const double maxFraction = std::clamp(toLog(displayRate * 0.5, 20, 20000), 0.0, 1.0);
        for (unsigned i = 0; i < before.size(); ++i) {
            const double f = maxFraction * i / static_cast<double>(before.size() - 1);
            const double hz = fromLog(f, 20, 20000);
            const float x = plotLeft + plotWidth * static_cast<float>(f);
            const double db = responseDb(filters.sections[0], filters.rate, hz)
                            + responseDb(filters.sections[1], filters.rate, hz);
            before[i] = {x, plotY(db)};
            after[i] = {x, plotY(-db)};
            if (showCuts) {
                const double cutDb = (highPass ? responseDb(cuts[0], displayRate, hz) : 0.0)
                                   + (lowPass ? responseDb(cuts[1], displayRate, hz) : 0.0);
                cutsLine[i] = {x, plotY(cutDb)};
            }
        }
        Pen edge(graphEdge);
        canvas.DrawRectangle(&edge, plot);
        const auto saved = canvas.Save();
        canvas.SetClip(plot);
        if (maxFraction < 1.0) {
            SolidBrush outside(Color(110, 19, 30, 32));
            const float graphEnd = plotLeft + plotWidth * static_cast<float>(maxFraction);
            canvas.FillRectangle(&outside, graphEnd, plotTop, plotLeft + plotWidth - graphEnd, plotHeight);
        }
        Pen ghost(Color(51, 221, 165, 104), 6.f), invert(off ? shadow : Color(208, 159, 99), 1.5f);
        invert.SetDashStyle(DashStyleDash);
        Pen emphasisPen(off ? muted : mint, 2.15f);
        Pen cutPen(off ? muted : cutsInk, 1.65f);
        cutPen.SetDashStyle(DashStyleDot);
        if (showCuts)
            canvas.DrawLines(&cutPen, cutsLine.data(), static_cast<INT>(cutsLine.size()));
        if (emphasisActive) {
            canvas.DrawLines(&ghost, after.data(), static_cast<INT>(after.size()));
            canvas.DrawLines(&invert, after.data(), static_cast<INT>(after.size()));
            canvas.DrawLines(&emphasisPen, before.data(), static_cast<INT>(before.size()));
        }
        canvas.Restore(saved);
        for (unsigned i = 0; i < bands.size(); ++i) {
            if (!enabled(bands[i].gain)) continue;
            const auto p = bandPoint(i);
            const Color node = off ? muted : (i == 0 ? mint : Color(241, 204, 143));
            const bool selected = draggedBand == static_cast<int>(i) ||
                (hasFocus && (focused == bands[i].gain || focused == bands[i].frequency));
            if (selected) {
                Pen focus(node, 1.f);
                canvas.DrawEllipse(&focus, p.X - 11, p.Y - 11, 22.f, 22.f);
            }
            SolidBrush fill(node);
            canvas.FillEllipse(&fill, p.X - 8, p.Y - 8, 16.f, 16.f);
            label(canvas, i == 0 ? L"A" : L"B", p.X - 8, p.Y - 9, 16, 18, 10, ink, true, true);
        }

        label(canvas, L"A", 27, bandRow, 19, controlHeight, 13, emphasisActive ? mint : muted, true);
        label(canvas, L"B", 306, bandRow, 19, controlHeight, 13, emphasisActive ? amber : muted, true);
        for (const auto& box : eqBoxes)
            drawEqControl(canvas, box, hasFocus);

        finish(canvas, RectF(16, cutTop, 568, 58), 9, Color(46, 60, 59), Color(36, 49, 49), railEdge);
        label(canvas, L"Filters", 27, cutTop, 90, 58, 13, paper, true);
        for (const auto& cut : cutKnobs) {
            const double n = displayed[cut.id];
            const bool active = cutEnabled(cut.id, n);
            const auto savedKnob = canvas.Save();
            canvas.TranslateTransform(cut.x, cutCenterY);
            canvas.ScaleTransform(0.42f, 0.42f);
            knob(canvas, 0, 0, static_cast<float>(n), hasFocus && focused == cut.id, off || !active, mint);
            canvas.Restore(savedKnob);
            wchar_t value[24] = L"Off";
            if (active) {
                const double hz = plain(cut.id, n);
                if (hz >= 1000.0) swprintf_s(value, L"%.2f kHz", hz / 1000.0);
                else swprintf_s(value, L"%.0f Hz", hz);
            }
            label(canvas, cut.name, cut.x + 31, cutTop + 9, 92, 20, 13, paper, true);
            label(canvas, value, cut.x + 31, cutTop + 28, 92, 20, 13, active && !off ? mint : muted);
        }
    }

    void drawEqControl(Graphics& canvas, const ControlBox& box, bool hasFocus)
    {
        const unsigned id = box.id;
        const bool usable = enabled(id);
        const bool focusedBox = usable && hasFocus && focused == static_cast<int>(id);
        rounded(canvas, box.x, box.y, box.width, controlHeight, 7,
                Color(23, 36, 38), focusedBox ? mint : railEdge);
        wchar_t value[32] {};
        const double amount = plain(id, displayed[id]);
        if (id == aType || id == bType) {
            swprintf_s(value, L"%s ▾", typeNames[static_cast<unsigned>(bandType(displayed[id]))]);
        } else if (id == aQ || id == bQ) {
            if (usable) swprintf_s(value, L"Q %.2f", amount);
            else swprintf_s(value, L"Q —");
        } else if (id == aGain || id == bGain) {
            swprintf_s(value, L"%+.1f", amount);
        } else if (amount >= 1000.0) {
            swprintf_s(value, L"%.2fk", amount / 1000.0);
        } else {
            swprintf_s(value, L"%.0f Hz", amount);
        }
        label(canvas, value, box.x, box.y, box.width, controlHeight, 12,
              usable ? paper : Color(133, 155, 150), focusedBox, true);
    }

    void draw(HDC dc)
    {
        RECT area {};
        GetClientRect(window, &area);
        if (area.right <= 0 || area.bottom <= 0)
            return;
        for (unsigned id = 0; id < parameterCount; ++id)
            displayed[id] = controller->getParamNormalized(id);
        displayRate = controller->curveSampleRate();
        Bitmap buffer(area.right, area.bottom, PixelFormat32bppPARGB);
        Graphics canvas(&buffer);
        canvas.Clear(chassis);
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        canvas.ScaleTransform(area.right / static_cast<float>(width), area.bottom / static_cast<float>(height));

        finish(canvas, RectF(7, 7, 586, height - 14), 12, rail, Color(29, 41, 42), Color(17, 25, 26));
        finish(canvas, RectF(11, 11, 578, 185), 8, Color(247, 241, 222),
               Color(218, 220, 199), Color(170, 180, 159));
        Pen lightEdge(Color(126, 255, 252, 232), 1.f), divider(Color(166, 173, 152), 1.f);
        canvas.DrawLine(&lightEdge, 17.f, 13.f, 583.f, 13.f);
        canvas.DrawLine(&divider, 300.f, 30.f, 300.f, 145.f);
        canvas.DrawLine(&lightEdge, 301.f, 30.f, 301.f, 145.f);

        const bool off = displayed[bypass] >= 0.5;
        const bool hasFocus = GetFocus() == window;
        for (unsigned i = 0; i < knobCenters.size(); ++i) {
            const unsigned id = order[i];
            const float x = knobCenters[i] - 65.f;
            const auto n = static_cast<float>(displayed[id]);
            const bool inactive = off || !enabled(id);
            knob(canvas, x + 65.f, 71.f, n, hasFocus && focused == static_cast<int>(id), inactive);
            wchar_t value[32] {};
            const double p = plain(id, n);
            if (id == threshold)
                swprintf_s(value, L"%.1f dBFS", p);
            else
                swprintf_s(value, L"%+.1f dB", p);
            finish(canvas, RectF(x + 17, 109, 96, 24), 5, Color(24, 42, 43),
                   Color(44, 65, 62), Color(111, 125, 111));
            label(canvas, value, x + 17, 109, 96, 24, 14, inactive ? paper : mint, true, true, L"Consolas");
            label(canvas, names[i], x, 136, 130, 22, 13, ink, true, true);
        }
        drawClipLight(canvas, off);
        const wchar_t* const shapes[] { L"Soft", L"Hard" };
        const wchar_t* const modes[] { L"Off", L"2×", L"4×" };
        label(canvas, L"Clip", 27, modeRow, 59, 31, 13, paper);
        segmented(canvas, shape, shapes, 2, 86, 61, hasFocus, off);
        label(canvas, L"Oversampling", 218, modeRow, 84, 31, 12, paper);
        segmented(canvas, oversampling, modes, 3, 303, 56, hasFocus, off);
        finish(canvas, RectF(490, modeRow, 82, 31), 9, off ? Color(86, 65, 43) : Color(54, 73, 72),
               off ? Color(59, 47, 31) : rail, hasFocus && focused == bypass ? mint : railEdge);
        const SolidBrush status(off ? amber : mint);
        canvas.FillEllipse(&status, 500.f, modeRow + 12.f, 6.f, 6.f);
        label(canvas, off ? L"Bypassed" : L"Bypass", 509, modeRow, 60, 31, 12,
              off ? amber : paper, true, true);
        drawResponse(canvas, hasFocus, off);
        Graphics target(dc);
        target.DrawImage(&buffer, 0, 0, area.right, area.bottom);
    }

    IPtr<Controller> controller;
    HMODULE instance = nullptr;
    HWND window = nullptr;
    ULONG_PTR graphicsToken = 0;
    std::array<double, parameterCount> displayed {};
    int focused = threshold, dragging = -1, lastY = 0;
    double dragValue = 0.0;
    int draggedBand = -1;
    double grabX = 0.0, grabY = 0.0, grabFrequency = 0.0, grabGain = 0.0;
    double displayRate = 48000.0;
    ClipLight clipLight = ClipLight::off;
    ULONGLONG clipLightHeldUntil = 0;
};

} // namespace

IPlugView* PLUGIN_API Controller::createView(FIDString type)
{
    return type && std::strcmp(type, ViewType::kEditor) == 0 ? new Editor(this) : nullptr;
}

} // namespace click
