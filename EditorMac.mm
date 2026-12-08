#import <AppKit/AppKit.h>

#include "Dsp.h"
#include "Plugin.h"
#include "public.sdk/source/common/pluginview.h"
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace click;

namespace {
constexpr int width = 600, height = 582;
const ViewRect editorRect(0, 0, width, height);
const NSRect graph = {{55, 269}, {510, 164}};
constexpr double graphRange = 2 * bandGainLimitDb;

NSColor* color(double r, double g, double b)
{
    return [NSColor colorWithSRGBRed:r green:g blue:b alpha:1];
}

void panel(NSRect rect, NSColor* fill)
{
    [fill setFill];
    [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:9 yRadius:9] fill];
}

void caption(NSString* text, CGFloat x, CGFloat y, NSColor* ink, CGFloat size = 12)
{
    [text drawAtPoint:NSMakePoint(x, y) withAttributes:@{
        NSFontAttributeName: [NSFont systemFontOfSize:size], NSForegroundColorAttributeName: ink
    }];
}

CGFloat graphY(double db)
{
    return NSMinY(graph) + NSHeight(graph) * (graphRange - std::clamp(db, -graphRange, graphRange)) / (2 * graphRange);
}

void line(NSPoint a, NSPoint b, NSColor* ink)
{
    [ink setStroke];
    [NSBezierPath strokeLineFromPoint:a toPoint:b];
}
}

@interface CTMacEditorView : NSView
- (instancetype)initWithController:(Controller*)controller;
- (void)stop;
@end

@implementation CTMacEditorView {
    Controller* _controller;
    Values _values;
    NSMutableDictionary<NSNumber*, NSControl*>* _controls;
    NSMutableDictionary<NSNumber*, NSTextField*>* _readouts;
    NSTimer* _timer;
    int _draggedBand;
    NSPoint _grab;
    double _grabFreq, _grabGain;
    double _rate;
    NSInteger _light;
    NSTimeInterval _holdUntil;
}

- (BOOL)isFlipped { return YES; }

- (instancetype)initWithController:(Controller*)controller
{
    self = [super initWithFrame:NSMakeRect(0, 0, width, height)];
    if (!self) return nil;
    _controller = controller;
    _values = defaults;
    _rate = controller->curveSampleRate();
    _draggedBand = -1;
    _controls = [NSMutableDictionary dictionary];
    _readouts = [NSMutableDictionary dictionary];
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    [self addSlider:threshold label:@"Threshold" x:54 y:51 length:205];
    [self addSlider:output label:@"Output" x:341 y:51 length:205];
    [self addSegments:shape names:@[@"Soft", @"Hard"] frame:NSMakeRect(57, 204, 135, 24)];
    [self addSegments:oversampling names:@[@"Off", @"2×", @"4×"] frame:NSMakeRect(291, 204, 168, 24)];
    [self addSegments:bypass names:@[@"Active", @"Bypass"] frame:NSMakeRect(466, 204, 111, 24)];
    [self addSegments:emphasisOn names:@[@"Off", @"On"] frame:NSMakeRect(111, 239, 105, 23)];
    [self addBand:0 x:53];
    [self addBand:1 x:313];
    [self addSlider:hpFreq label:@"High-pass" x:114 y:540 length:170];
    [self addSlider:lpFreq label:@"Low-pass" x:388 y:540 length:170];

    _controller->pollClipReduction();
    [self refresh];
    __weak CTMacEditorView* weakView = self;
    _timer = [NSTimer timerWithTimeInterval:0.04 repeats:YES block:^(NSTimer*) { [weakView refresh]; }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
    return self;
}

- (void)addSlider:(click::Parameter)id label:(NSString*)label x:(CGFloat)x y:(CGFloat)y length:(CGFloat)length
{
    NSSlider* slider = [[NSSlider alloc] initWithFrame:NSMakeRect(x, y, length, 22)];
    slider.minValue = 0;
    slider.maxValue = 1;
    slider.continuous = YES;
    [slider setAccessibilityLabel:label];
    [self registerControl:slider forParameter:id];
    NSTextField* readout = [NSTextField labelWithString:@""];
    readout.font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightMedium];
    readout.alignment = NSTextAlignmentCenter;
    readout.frame = NSMakeRect(x, y - 18, length, 17);
    _readouts[@(id)] = readout;
    [self addSubview:readout];
}

- (void)addSegments:(click::Parameter)id names:(NSArray<NSString*>*)names frame:(NSRect)frame
{
    NSSegmentedControl* control = [NSSegmentedControl segmentedControlWithLabels:names
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(controlChanged:)];
    control.frame = frame;
    [self registerControl:control forParameter:id];
}

- (void)addBand:(unsigned)index x:(CGFloat)x
{
    const auto ids = bands[index];
    NSPopUpButton* menu = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(x, 461, 106, 25) pullsDown:NO];
    [menu addItemsWithTitles:@[@"Off", @"Low shelf", @"Bell", @"High shelf"]];
    [menu setAccessibilityLabel:index ? @"Band B type" : @"Band A type"];
    [self registerControl:menu forParameter:ids.type];
    [self addSlider:ids.q label:index ? @"Band B Q" : @"Band A Q" x:x + 127 y:463 length:109];
}

- (void)registerControl:(NSControl*)control forParameter:(click::Parameter)id
{
    control.tag = id;
    control.target = self;
    control.action = @selector(controlChanged:);
    _controls[@(id)] = control;
    [self addSubview:control];
}

- (void)setParameter:(click::Parameter)id value:(double)value
{
    value = std::clamp(value, 0.0, 1.0);
    _controller->setParamNormalized(id, value);
    _controller->performEdit(id, value);
}

- (void)controlChanged:(NSControl*)sender
{
    const auto id = static_cast<click::Parameter>(sender.tag);
    double value = sender.doubleValue;
    if ([sender isKindOfClass:NSSegmentedControl.class]) {
        NSSegmentedControl* seg = (NSSegmentedControl*)sender;
        value = double(seg.selectedSegment) / (seg.segmentCount - 1);
    } else if ([sender isKindOfClass:NSPopUpButton.class]) {
        value = ((NSPopUpButton*)sender).indexOfSelectedItem / 3.0;
    }
    _controller->beginEdit(id);
    [self setParameter:id value:value];
    _controller->endEdit(id);
    [self refresh];
}

- (void)refresh
{
    if (!_controller) return;
    auto values = defaults;
    for (unsigned id = 0; id < parameterCount; ++id)
        values[id] = _controller->getParamNormalized(id);
    const bool enabled = values[emphasisOn] >= 0.5;
    for (NSNumber* key in _controls) {
        unsigned id = key.unsignedIntValue;
        NSControl* control = _controls[key];
        if ([control isKindOfClass:NSSegmentedControl.class]) {
            NSSegmentedControl* seg = (NSSegmentedControl*)control;
            seg.selectedSegment = std::lround(values[id] * (seg.segmentCount - 1));
        } else if ([control isKindOfClass:NSPopUpButton.class]) {
            [(NSPopUpButton*)control selectItemAtIndex:static_cast<NSInteger>(bandType(values[id]))];
            control.enabled = enabled;
        } else {
            control.doubleValue = values[id];
        }
    }
    for (const auto& ids : bands)
        [_controls[@(ids.q)] setEnabled:enabled && bandType(values[ids.type]) == BandType::bell];
    _readouts[@(threshold)].stringValue = [NSString stringWithFormat:@"Threshold  %.1f dBFS", plain(threshold, values[threshold])];
    _readouts[@(output)].stringValue = [NSString stringWithFormat:@"Output  %+.1f dB", plain(output, values[output])];
    for (auto id : {aQ, bQ})
        _readouts[@(id)].stringValue = [NSString stringWithFormat:@"Q %.2f", plain(id, values[id])];
    for (auto id : {hpFreq, lpFreq}) {
        NSString* name = id == hpFreq ? @"High-pass" : @"Low-pass";
        _readouts[@(id)].stringValue = cutEnabled(id, values[id])
            ? [NSString stringWithFormat:@"%@   %.0f Hz", name, plain(id, values[id])]
            : [NSString stringWithFormat:@"%@   Off", name];
    }
    const auto now = NSProcessInfo.processInfo.systemUptime;
    const double reduction = _controller->pollClipReduction();
    const auto db = -20.0 * std::log10(std::max(1e-9, 1.0 - reduction));
    const NSInteger next = db >= 6 ? 4 : db >= 3 ? 3 : db >= 1 ? 2 : reduction > 0 ? 1 : 0;
    const auto oldLight = _light;
    if (values[bypass] >= 0.5) _light = 0;
    else if (next >= _light || now >= _holdUntil) {
        _light = next;
        _holdUntil = now + 0.16;
    }
    const double rate = _controller->curveSampleRate();
    if (values != _values || rate != _rate || oldLight != _light) {
        _values = values;
        _rate = rate;
        self.needsDisplay = YES;
    }
}

- (NSPoint)bandPoint:(unsigned)index
{
    const auto ids = bands[index];
    const double db = plain(ids.gain, _values[ids.gain]);
    const bool bell = bandType(_values[ids.type]) == BandType::bell;
    return NSMakePoint(NSMinX(graph) + _values[ids.frequency] * NSWidth(graph), graphY(bell ? db : db * 0.5));
}

- (void)drawRect:(NSRect)dirty
{
    [super drawRect:dirty];
    NSColor* text = color(.87, .9, .85);
    NSColor* grid = color(.21, .29, .28);
    NSColor* mint = color(.61, .93, .83);
    NSColor* amber = color(.97, .75, .49);
    panel(self.bounds, color(.12, .16, .16));
    panel(NSMakeRect(14, 14, 572, 168), color(.18, .24, .24));
    const std::array<NSColor*, 5> lights {color(.12,.16,.16), color(.3,.88,.51),
        color(.96,.87,.33), color(1,.64,.29), color(.96,.36,.32)};
    [lights[_light] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(294, 155, 12, 12)] fill];
    caption(@"Clip", 25, 209, text);
    caption(@"Oversampling", 199, 209, text);
    caption(@"Emphasis", 23, 242, text, 14);
    panel(graph, color(.07, .12, .13));
    for (int db = -48; db <= 48; db += 12) {
        const auto y = graphY(db);
        line(NSMakePoint(NSMinX(graph), y), NSMakePoint(NSMaxX(graph), y), db == 0 ? text : grid);
        caption([NSString stringWithFormat:@"%+d", db], 25, y - 6, text, 10);
    }
    for (const auto f : {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000}) {
        const auto x = NSMinX(graph) + toLog(f, 20, 20000) * NSWidth(graph);
        line(NSMakePoint(x, NSMinY(graph)), NSMakePoint(x, NSMaxY(graph)), grid);
        NSString* label = f < 1000 ? [NSString stringWithFormat:@"%d", f] : [NSString stringWithFormat:@"%dk", f / 1000];
        caption(label, x - 8, NSMaxY(graph) + 4, text, 10);
    }
    const bool emph = _values[emphasisOn] >= 0.5;
    const bool hp = cutEnabled(hpFreq, _values[hpFreq]), lp = cutEnabled(lpFreq, _values[lpFreq]);
    const auto filters = emphasisFilters(_rate, modeFor(_values[oversampling]), _values);
    const auto cuts = cutFilters(_rate, _values);
    NSBezierPath* pre = [NSBezierPath bezierPath];
    NSBezierPath* post = [NSBezierPath bezierPath];
    NSBezierPath* cut = [NSBezierPath bezierPath];
    const double maxPosition = std::clamp(toLog(_rate * 0.5, 20, 20000), 0.0, 1.0);
    for (unsigned i = 0; i <= 256; ++i) {
        const double position = i * maxPosition / 256.0;
        const auto hz = fromLog(position, 20, 20000);
        const auto x = NSMinX(graph) + position * NSWidth(graph);
        const auto db = responseDb(filters.sections[0], filters.rate, hz) + responseDb(filters.sections[1], filters.rate, hz);
        const auto cutsDb = (hp ? responseDb(cuts[0], _rate, hz) : 0.0) + (lp ? responseDb(cuts[1], _rate, hz) : 0.0);
        if (i == 0) {
            [pre moveToPoint:NSMakePoint(x, graphY(db))];
            [post moveToPoint:NSMakePoint(x, graphY(-db))];
            [cut moveToPoint:NSMakePoint(x, graphY(cutsDb))];
        } else {
            [pre lineToPoint:NSMakePoint(x, graphY(db))];
            [post lineToPoint:NSMakePoint(x, graphY(-db))];
            [cut lineToPoint:NSMakePoint(x, graphY(cutsDb))];
        }
    }
    if (hp || lp) {
        const CGFloat dots[] {1, 4};
        [cut setLineDash:dots count:2 phase:0];
        [color(.68,.8,.94) setStroke];
        [cut stroke];
    }
    if (emph) {
        const CGFloat dashes[] {5, 3};
        [post setLineDash:dashes count:2 phase:0];
        [amber setStroke];
        [post stroke];
        [mint setStroke];
        pre.lineWidth = 2;
        [pre stroke];
        for (unsigned i = 0; i < bands.size(); ++i) {
            if (bandType(_values[bands[i].type]) == BandType::off) continue;
            const NSPoint pt = [self bandPoint:i];
            [(i ? amber : mint) setFill];
            [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(pt.x - 8, pt.y - 8, 16, 16)] fill];
            caption(i ? @"B" : @"A", pt.x - 3.5, pt.y - 7, color(.06,.15,.14), 10);
        }
    }
    caption(@"A", 30, 468, mint);
    caption(@"B", 291, 468, amber);
    caption(@"Filters", 31, 543, text);
}

- (void)mouseDown:(NSEvent*)event
{
    if (_values[emphasisOn] < 0.5) return;
    _grab = [self convertPoint:event.locationInWindow fromView:nil];
    double nearest = 12.0;
    for (unsigned i = 0; i < bands.size(); ++i) {
        if (bandType(_values[bands[i].type]) == BandType::off) continue;
        const NSPoint pt = [self bandPoint:i];
        const auto distance = std::hypot(_grab.x - pt.x, _grab.y - pt.y);
        if (distance < nearest) {
            _draggedBand = static_cast<int>(i);
            nearest = distance;
        }
    }
    if (_draggedBand < 0) return;
    const auto ids = bands[_draggedBand];
    _grabFreq = _values[ids.frequency];
    _grabGain = _values[ids.gain];
    _controller->beginEdit(ids.frequency);
    _controller->beginEdit(ids.gain);
    if (event.clickCount == 2) {
        [self setParameter:ids.gain value:defaults[ids.gain]];
        [self finishDrag];
        [self refresh];
    }
}

- (void)mouseDragged:(NSEvent*)event
{
    if (_draggedBand < 0) return;
    const auto ids = bands[_draggedBand];
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    const double fine = event.modifierFlags & NSEventModifierFlagShift ? 0.2 : 1;
    const bool bell = bandType(_values[ids.type]) == BandType::bell;
    [self setParameter:ids.frequency value:_grabFreq + (point.x - _grab.x) * fine / NSWidth(graph)];
    [self setParameter:ids.gain value:_grabGain + (_grab.y - point.y) * fine / NSHeight(graph) * (bell ? 2 : 4)];
    [self refresh];
}

- (void)finishDrag
{
    if (_draggedBand < 0) return;
    const auto ids = bands[_draggedBand];
    _controller->endEdit(ids.frequency);
    _controller->endEdit(ids.gain);
    _draggedBand = -1;
}

- (void)mouseUp:(NSEvent*)event { [self finishDrag]; }

- (void)stop
{
    [self finishDrag];
    [_timer invalidate];
    _timer = nil;
    _controller = nullptr;
}
@end

namespace click {
namespace {
class EditorMac final : public CPluginView {
public:
    explicit EditorMac(Controller* controller) : CPluginView(&editorRect), owner(controller) {}
    ~EditorMac() override { removed(); }

    tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override
    {
        return type && std::strcmp(type, kPlatformTypeNSView) == 0 ? kResultTrue : kResultFalse;
    }

    tresult PLUGIN_API attached(void* parent, FIDString type) override
    {
        if (!parent || view || isPlatformTypeSupported(type) != kResultTrue) return kResultFalse;
        view = [[CTMacEditorView alloc] initWithController:owner.get()];
        if (!view) return kResultFalse;
        [(__bridge NSView*)parent addSubview:view];
        return CPluginView::attached(parent, type);
    }

    tresult PLUGIN_API removed() override
    {
        [view stop];
        [view removeFromSuperview];
        view = nil;
        return CPluginView::removed();
    }

    tresult PLUGIN_API onSize(ViewRect* size) override
    {
        if (!size || size->getWidth() != width || size->getHeight() != height) return kInvalidArgument;
        return CPluginView::onSize(size);
    }

private:
    IPtr<Controller> owner;
    CTMacEditorView* view = nil;
};
}

IPlugView* PLUGIN_API Controller::createView(FIDString type)
{
    return type && std::strcmp(type, ViewType::kEditor) == 0 ? new EditorMac(this) : nullptr;
}
}
