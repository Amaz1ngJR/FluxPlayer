/**
 * @file WebLogin_mac.mm
 * @brief macOS WKWebView 内置登录窗口实现
 *
 * 用 Cocoa NSWindow 包裹 WKWebView，弹出模态登录窗口。
 * 用户点击「使用网页登录状态」后通过 WKHTTPCookieStore 异步读取 cookies，
 * 转换为 NetscapeCookie 列表返回。
 *
 * 设计要点：
 * - 整个流程在主线程阻塞执行（NSApp runModalForWindow），
 *   保证返回时 cookies 已全部到手；
 * - 异步 cookie 回调依赖主线程 RunLoop，因此不能用 dispatch_semaphore_wait
 *   阻塞主线程，必须由回调内部调用 stopModalWithCode 退出模态；
 * - 默认 WKWebsiteDataStore：与系统其他 WebKit 内容隔离，不影响 Safari。
 */

#include "FluxPlayer/utils/WebLogin.h"
#include "FluxPlayer/utils/Logger.h"
#include "FluxPlayer/utils/BrowserCapture.h"
#include "BrowserMediaCatalog.h"
#include "BrowserPreviewService.h"

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <string>
#include <vector>

// 模态返回码：自定义值，避免与系统常量冲突
static const NSInteger kWebLoginModalCancel   = 1001;
static const NSInteger kWebLoginModalComplete = 1002;
static const NSInteger kWebLoginModalFailed   = 1003;
static const NSInteger kWebLoginModalUseExisting = 1004;
static const NSInteger kWebLoginModalCapture = 1005;

// ───────────────────────────────────────────────
// Objective-C 委托：处理按钮回调和窗口关闭事件
// ───────────────────────────────────────────────
@interface FPWebLoginController : NSObject <NSWindowDelegate, WKNavigationDelegate, WKScriptMessageHandler, NSTableViewDataSource, NSTableViewDelegate>
{
@public
    FluxPlayer::BrowserMediaCatalog catalog;
    FluxPlayer::BrowserPreviewService previews;
    std::vector<int> rows;
    FluxPlayer::ExtractedStream selected;
}
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) WKWebView* webView;
@property(nonatomic, strong) NSTextField* statusLabel;  ///< 当前 URL 提示
@property(nonatomic, strong) NSButton* completeButton;
@property(nonatomic, strong) NSButton* useExistingButton;
@property(nonatomic, assign) NSInteger pendingResponse;  ///< 0 表示活动中；非零阻止迟到回调结束其他模态窗口
@property(nonatomic, copy)   NSString* pageUrlString;
@property(nonatomic, strong) NSMutableArray<NSHTTPCookie*>* readCookies;
@property(nonatomic, strong) NSTableView* streamPicker;
@property(nonatomic, assign) NSButton* panelToggle;
@property(nonatomic, strong) NSButton* captureButton;
@property(nonatomic, assign) BOOL refreshPending;
@property(nonatomic, assign) BOOL readingCookies;
/// 捕获后为真：此后每个新文档都必须重新进入暂停态。
@property(nonatomic, assign) BOOL pageMediaSuspended;
@property(nonatomic, assign) BOOL captureHandoffPending;
- (void)suspendPageMedia;
@end

@implementation FPWebLoginController

- (void)finishWithResponse:(NSInteger)response {
    // Cookie 异步读取可能晚于取消返回；旧回调不能结束下一次模态窗口。
    if (self.pendingResponse != 0) return;
    self.pendingResponse = response;
    [NSApp stopModalWithCode:response];
}

- (void)dealloc {
    // 本文件使用 MRC，strong/copy 属性必须显式释放。
    [_window release];
    [_webView release];
    [_statusLabel release];
    [_completeButton release];
    [_useExistingButton release];
    [_pageUrlString release];
    [_readCookies release];
    [_streamPicker release];
    [_captureButton release];
    [super dealloc];
}

- (void)onCompleteClicked:(id)sender {
    if (self.captureHandoffPending || self.readingCookies || self.pendingResponse != 0) return;
    [self suspendPageMedia];
    // yt-dlp only needs cookies. The WebView is destroyed before extraction;
    // do not require successful capture or frame confirmation for this path.
    [self readCookiesForResponse:kWebLoginModalComplete];
}

- (void)onCaptureClicked:(id)sender {
    if (self.captureHandoffPending || self.readingCookies || self.pendingResponse != 0) return;
    const auto row = self.streamPicker.selectedRow;
    const int index = static_cast<size_t>(row) < rows.size() ? rows[row] : -1;
    if (index < 0 || index >= (NSInteger)catalog.cards.size()) {
        self.statusLabel.stringValue = @"请先在网页点击播放，等待捕获到媒体后再继续";
        return;
    }
    const auto& stream = catalog.cards[index].stream;
    // 两类都不能直接交给 FFmpeg，但原因不同：调度地址需要网页按需生成，
    // 保护流则根本不在原生处理范围。混成一句会把调度误报成 DRM。
    if (stream.webMedia != FluxPlayer::WebMediaState::Native &&
        stream.cctvProtection == FluxPlayer::CctvProtectionMode::None) {
        if (stream.webMedia == FluxPlayer::WebMediaState::Scheduling) {
            self.statusLabel.stringValue = @"此清单的分片调度尚未支持，暂不能交给 FluxPlayer 播放";
        } else {
            self.statusLabel.stringValue = @"此视频包含暂不支持的保护流，无法交给 FluxPlayer 播放";
        }
        return;
    }
    // 捕获即交接：网页媒体必须先停下，且不再自动恢复。静音不算停止。
    self.pageMediaSuspended = YES;
    self.captureHandoffPending = YES;
    previews.cancel();
    selected = stream;
    for (const auto& card : catalog.cards)
        if (!card.stream.hlsSourceUrl.empty()) selected.hlsManifestCandidates.push_back(card.stream.hlsSourceUrl);
    self.captureButton.enabled = NO;
    self.completeButton.enabled = NO;
    self.streamPicker.enabled = NO;
    [self confirmMediaHandoff:0];
}

- (void)confirmMediaHandoff:(NSInteger)attempt {
    if (self.pendingResponse != 0 || !self.captureHandoffPending) return;
    [self.webView evaluateJavaScript:[NSString stringWithUTF8String:FluxPlayer::browserMediaSuspendScript()]
        completionHandler:^(id result, NSError* error) {
            if (self.pendingResponse != 0 || !self.captureHandoffPending) return;
            const bool stopped = !error && [result isKindOfClass:[NSString class]] &&
                FluxPlayer::browserMediaSuspensionConfirmed([(NSString*)result UTF8String] ?: "");
            if (stopped) {
                self.captureHandoffPending = NO;
                LOG_INFO("WebLogin: 网页音视频和子页面均已暂停，开始读取 Cookie");
                [self readCookiesForResponse:kWebLoginModalCapture];
            } else if (attempt < 14) {
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC),dispatch_get_main_queue(), ^{[self confirmMediaHandoff:attempt + 1];});
            } else {
                self.captureHandoffPending = NO;
                self.captureButton.enabled = YES;
                self.completeButton.enabled = YES;
                self.streamPicker.enabled = YES;
                self.statusLabel.stringValue = @"未能确认网页及子页面全部停止播放，请关闭此页后重试";
                LOG_WARN("WebLogin: 网页暂停未确认，拒绝交接");
            }
        }];
}

- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    // No new document may briefly autoplay while handoff is being confirmed.
    decisionHandler(self.pageMediaSuspended ? WKNavigationActionPolicyCancel : WKNavigationActionPolicyAllow);
}

- (void)refreshCards {
    self.refreshPending = NO;
    if (!self.streamPicker || self.readingCookies || self.captureHandoffPending) return;
    rows = catalog.rows();
    [self.streamPicker reloadData];
    auto pinned = catalog.pinned < 0 ? rows.end() : std::find(rows.begin(), rows.end(), catalog.pinned);
    if (!rows.empty()) [self.streamPicker selectRowIndexes:[NSIndexSet indexSetWithIndex:
        pinned == rows.end() ? 0 : pinned - rows.begin()] byExtendingSelection:NO];
    self.panelToggle.title = [NSString stringWithFormat:@"%@媒体列表 (%lu)",
        self.streamPicker.enclosingScrollView.hidden ? @"展开" : @"收起", (unsigned long)catalog.cards.size()];
    self.captureButton.enabled = !catalog.cards.empty();
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView { return rows.empty() ? 1 : rows.size(); }

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    using Card = FluxPlayer::BrowserCard;
    const int slot = static_cast<size_t>(row) < rows.size() ? rows[row] : -1;
    const bool valid = static_cast<size_t>(slot) < catalog.cards.size();
    NSTableCellView* cell = [tableView makeViewWithIdentifier:@"media" owner:self];
    if (!cell) {
        cell = [[[NSTableCellView alloc] initWithFrame:NSMakeRect(0,0,column.width,84)] autorelease];
        cell.identifier = @"media";
        NSImageView* image = [[[NSImageView alloc] initWithFrame:NSMakeRect(5,10,Card::width,Card::height)] autorelease];
        image.imageScaling = NSImageScaleProportionallyUpOrDown;
        [cell addSubview:image];
        cell.imageView = image;
        NSTextField* text = [NSTextField wrappingLabelWithString:@""];
        text.font = [NSFont systemFontOfSize:12];
        text.maximumNumberOfLines = 4;
        text.autoresizingMask = NSViewWidthSizable;
        [cell addSubview:text];
        cell.textField = text;
    }
    const CGFloat left = valid ? 126 : 10;
    cell.textField.frame = NSMakeRect(left,8,column.width-left-8,68);
    cell.textField.stringValue = rows.empty() ? @"尚未捕获视频，请在网页中点击播放" :
        ([NSString stringWithUTF8String:catalog.label(slot).c_str()] ?: @"视频");
    cell.toolTip = cell.textField.stringValue;
    cell.imageView.image = valid ? [NSImage imageNamed:NSImageNameQuickLookTemplate] : nil;
    if (valid && !catalog.cards[slot].rgba.empty()) {
        NSBitmapImageRep* rep = [[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
            pixelsWide:Card::width pixelsHigh:Card::height bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES
            isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:Card::width*4 bitsPerPixel:32] autorelease];
        if (rep.bitmapData) {
            const auto& bytes = catalog.cards[slot].rgba;
            std::copy(bytes.begin(), bytes.end(), rep.bitmapData);
            NSImage* image = [[[NSImage alloc] initWithSize:NSMakeSize(Card::width, Card::height)] autorelease];
            [image addRepresentation:rep];
            cell.imageView.image = image;
        }
    }
    return cell;
}

- (void)chooseCard:(NSTableView*)sender {
    const auto row = sender.selectedRow;
    if (static_cast<size_t>(row) >= rows.size()) return;
    const int slot = rows[row];
    if (slot < 0) catalog.expanded = true;
    else {
        catalog.pinned = slot;
        previews.retry(catalog,slot);
    }
    [self refreshCards];
}

- (void)togglePanel:(NSButton*)sender {
    NSScrollView* panel = self.streamPicker.enclosingScrollView;
    panel.hidden = !panel.hidden;
    NSRect frame = self.webView.frame;
    frame.size.width = self.webView.superview.bounds.size.width - (panel.hidden ? 0 : panel.frame.size.width);
    self.webView.frame = frame;
    [self refreshCards];
}

- (void)pollPreviews:(NSTimer*)timer {
    if (!self.pendingResponse && !self.readingCookies && !self.captureHandoffPending &&
        !self.streamPicker.enclosingScrollView.hidden && previews.tick(catalog)) [self refreshCards];
}

// 只暂停、不启动播放。注入的守护脚本在每个 frame 内自行生效。
- (void)suspendPageMedia {
    self.pageMediaSuspended = YES;
    [self.webView evaluateJavaScript:@"window.__fluxSuspendMedia ? window.__fluxSuspendMedia() : ''"
                   completionHandler:^(id result, NSError* error) {
        if (error || ![result isKindOfClass:[NSString class]] || [result length] == 0)
            LOG_WARN("WebLogin: 无法确认网页媒体已暂停（守护脚本未生效）");
        else
            LOG_INFO(std::string("WebLogin: 网页媒体暂停结果 ") + [(NSString*)result UTF8String]);
    }];
}

- (void)readCookiesForResponse:(NSInteger)response {
    if (self.readingCookies || self.pendingResponse != 0) return;
    self.readingCookies = YES;
    previews.cancel();
    // 防止重复点击：禁用按钮
    self.useExistingButton.enabled = NO;
    self.completeButton.enabled = NO;
    self.captureButton.enabled = NO;
    self.streamPicker.enabled = NO;
    self.completeButton.title = @"读取登录信息中…";

    // 异步读取所有 cookies
    WKHTTPCookieStore* store = self.webView.configuration.websiteDataStore.httpCookieStore;
    [store getAllCookies:^(NSArray<NSHTTPCookie *> * _Nonnull cookies) {
        if (self.pendingResponse != 0) return;
        self.readCookies = [NSMutableArray arrayWithArray:cookies];
        // CookieStore 回调在主线程执行，不再排入一个可能跨越模态生命周期的任务。
        [self finishWithResponse:response];
    }];
}

- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message {
    if (self.pendingResponse != 0 || self.readingCookies || ![message.body isKindOfClass:[NSString class]]) return;
    NSString* payload = (NSString*)message.body;
    if (FluxPlayer::logBrowserNetworkObservation(payload.UTF8String ?: "")) return;
    if (self.captureHandoffPending || !catalog.receive(payload.UTF8String ?: "")) return;
    if (catalog.cards.empty()) { previews.cancel(); [self refreshCards]; }
    else if (!self.refreshPending) {
        self.refreshPending = YES;
        [self performSelector:@selector(refreshCards) withObject:nil afterDelay:0.05
            inModes:@[NSModalPanelRunLoopMode, NSDefaultRunLoopMode]];
    }
}

- (void)webView:(WKWebView*)webView didStartProvisionalNavigation:(WKNavigation*)navigation {
    // 页面自己触发导航会得到一个新的文档，守卫默认重新允许播放；
    // 交接之后必须在新文档上再停一次。
    if (self.pageMediaSuspended) [self suspendPageMedia];
    if (self.readingCookies) return;
    catalog = {};
    previews.cancel();
    [self refreshCards];
    self.captureButton.enabled = NO;
}

- (void)onUseExistingClicked:(id)sender {
    [self finishWithResponse:kWebLoginModalUseExisting];
}

- (void)onCancelClicked:(id)sender {
    [self finishWithResponse:kWebLoginModalCancel];
}

// 用户关闭窗口（红色按钮 / Cmd+W）等同于取消
- (BOOL)windowShouldClose:(NSWindow*)sender {
    [self finishWithResponse:kWebLoginModalCancel];
    return NO;  // 退出模态后由统一清理路径销毁窗口和网页。
}

// WKWebView 导航完成回调：更新地址栏标签
- (void)webView:(WKWebView*)webView didFinishNavigation:(WKNavigation*)navigation {
    if (self.pageMediaSuspended) [self suspendPageMedia];
    NSString* url = webView.URL.absoluteString ?: @"";
    self.statusLabel.stringValue = url;
}

// 加载失败：写日志，但不退出模态（用户可能输入错误，刷新即可）
- (void)webView:(WKWebView*)webView didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    NSLog(@"[FluxPlayer] WebLogin 导航失败: %@", error.localizedDescription);
}

- (void)webView:(WKWebView*)webView didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    NSLog(@"[FluxPlayer] WebLogin 预导航失败: %@", error.localizedDescription);
}

@end

namespace FluxPlayer {

namespace {

// 把 NSHTTPCookie 转成 NetscapeCookie
NetscapeCookie convertCookie(NSHTTPCookie* c) {
    NetscapeCookie out;
    out.domain = std::string(c.domain.UTF8String ?: "");
    // domain 以 '.' 开头视为通配子域；NSHTTPCookie 没有显式的 includeSubdomains
    out.includeSubdomains = (!out.domain.empty() && out.domain.front() == '.');
    out.path = std::string((c.path.UTF8String) ?: "/");
    if (out.path.empty()) out.path = "/";
    out.secure = c.isSecure ? true : false;
    if (c.expiresDate) {
        out.expires = static_cast<int64_t>([c.expiresDate timeIntervalSince1970]);
        if (out.expires < 0) out.expires = 0;
    } else {
        out.expires = 0;  // session cookie
    }
    out.name = std::string(c.name.UTF8String ?: "");
    out.value = std::string(c.value.UTF8String ?: "");
    out.httpOnly = c.isHTTPOnly ? true : false;
    return out;
}

// 从用户 URL 里提取主机，用于过滤 cookies（只保留同域名相关的）
std::string extractHost(const std::string& url) {
    size_t schemeEnd = url.find("://");
    size_t start = (schemeEnd == std::string::npos) ? 0 : schemeEnd + 3;
    size_t end = url.size();
    for (size_t i = start; i < url.size(); ++i) {
        char ch = url[i];
        if (ch == '/' || ch == '?' || ch == '#') { end = i; break; }
    }
    std::string host = url.substr(start, end - start);
    size_t colon = host.find(':');
    if (colon != std::string::npos) host = host.substr(0, colon);
    size_t at = host.find('@');
    if (at != std::string::npos) host = host.substr(at + 1);
    for (auto& ch : host) ch = (char)tolower((unsigned char)ch);
    return host;
}

// 判断 cookie 是否归属用户访问的主机（含通配子域）
bool cookieRelevant(NSHTTPCookie* c, const std::string& host) {
    if (host.empty()) return false;
    std::string d = std::string(c.domain.UTF8String ?: "");
    if (d.empty()) return false;
    // 去开头的 '.'
    std::string dn = d;
    if (!dn.empty() && dn.front() == '.') dn.erase(dn.begin());
    if (dn.empty()) return false;
    if (host == dn) return true;
    if (host.size() > dn.size() &&
        host[host.size() - dn.size() - 1] == '.' &&
        host.compare(host.size() - dn.size(), dn.size(), dn) == 0) {
        return true;
    }
    return false;
}

} // namespace

bool WebLogin::isSupported() {
    return true;
}

WebLoginOutcome WebLogin::showLoginDialog(const std::string& pageUrl) {
    WebLoginOutcome outcome;

    // 必须在主线程调用：WKWebView / NSWindow 都要求主线程访问
    if (![NSThread isMainThread]) {
        outcome.result = WebLoginResult::Failed;
        outcome.error = "WebLogin 必须在主线程调用";
        return outcome;
    }

    @autoreleasepool {
        NSString* pageUrlString = [NSString stringWithUTF8String:pageUrl.c_str()];
        NSURL* url = pageUrlString ? [NSURL URLWithString:pageUrlString] : nil;
        if (!url) {
            outcome.result = WebLoginResult::Failed;
            outcome.error = "无效的 URL: " + pageUrl;
            return outcome;
        }
        // ── 创建窗口 ──
        const CGFloat winW = MIN(1220, NSScreen.mainScreen.visibleFrame.size.width), winH = 720;
        NSRect frame = NSMakeRect(0, 0, winW, winH);
        NSUInteger style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable;
        NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                        styleMask:style
                                                          backing:NSBackingStoreBuffered
                                                            defer:NO];
        [window setReleasedWhenClosed:NO]; // MRC：统一清理显式释放，避免 close 隐式重复释放。
        [window setTitle:@"FluxPlayer 网络视频 — 选择提取方式：网页捕获 或 yt-dlp"];
        [window setContentMinSize:NSMakeSize(660, 360)];
        [window center];

        FPWebLoginController* ctrl = [[FPWebLoginController alloc] init];
        ctrl.window = window;
        ctrl.pageUrlString = pageUrlString;
        [window setDelegate:ctrl];

        NSView* content = [window contentView];

        // ── WebView 配置 ──
        WKWebViewConfiguration* config = [[WKWebViewConfiguration alloc] init];
        // 默认 dataStore 提供持久化 cookie；FluxPlayer 自己最终读取后写入 web_cookies.txt
        config.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
        // 登录页不是播放页，禁止网页在未获得用户播放操作时自动启动音视频。
        config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeAll;
        WKUserContentController* scripts = config.userContentController;
        [scripts addScriptMessageHandler:ctrl name:@"fluxCapture"];
        WKUserScript* captureScript = [[WKUserScript alloc]
            initWithSource:[NSString stringWithUTF8String:browserCaptureScript(true)]
            injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:NO];
        [scripts addUserScript:captureScript];
        [captureScript release];
        // 网页播放由用户在页面上自行开始；守护脚本只负责在交接后把它停下并阻止重播。
        WKUserScript* guardScript = [[WKUserScript alloc]
            initWithSource:[NSString stringWithUTF8String:browserMediaGuardScript(false)]
            injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:NO];
        [scripts addUserScript:guardScript];
        [guardScript release];

        const CGFloat bottomBarH = 90.0, panelWidth = 328;
        NSRect webFrame = NSMakeRect(0, bottomBarH, winW - panelWidth, winH - bottomBarH - 28);
        WKWebView* webView = [[WKWebView alloc] initWithFrame:webFrame configuration:config];
        webView.navigationDelegate = ctrl;
        webView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        [content addSubview:webView];
        ctrl.webView = webView;

        // ── 顶部地址栏（只读，显示当前 URL） ──
        NSRect labelFrame = NSMakeRect(12, winH - 26, winW - 24, 22);
        NSTextField* statusLabel = [[NSTextField alloc] initWithFrame:labelFrame];
        statusLabel.editable = NO;
        statusLabel.bordered = NO;
        statusLabel.bezeled = NO;
        statusLabel.drawsBackground = NO;
        statusLabel.selectable = YES;
        statusLabel.font = [NSFont systemFontOfSize:11];
        statusLabel.textColor = [NSColor secondaryLabelColor];
        statusLabel.stringValue = ctrl.pageUrlString;
        statusLabel.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
        [content addSubview:statusLabel];
        ctrl.statusLabel = statusLabel;

        // ── 底部按钮区 ──
        auto addPath = [&](NSString* name, NSString* hint, CGFloat y) {
            NSTextField* label = [NSTextField labelWithString:name];
            label.font = [NSFont boldSystemFontOfSize:13];
            label.frame = NSMakeRect(14,y+6,100,20);
            label.autoresizingMask = NSViewMaxXMargin | NSViewMaxYMargin;
            [content addSubview:label];
            NSTextField* detail = [NSTextField labelWithString:hint];
            detail.textColor = NSColor.secondaryLabelColor;
            detail.font = [NSFont systemFontOfSize:12];
            detail.frame = NSMakeRect(114,y+6,winW-504,20);
            detail.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
            [content addSubview:detail];
        };
        addPath(@"① 网页捕获", @"在网页播放，从列表选视频", 50);
        addPath(@"② yt-dlp", @"直接解析原始网页地址", 10);
        // 取消
        NSButton* cancelBtn = [[NSButton alloc] initWithFrame:NSMakeRect(winW - 84, 10, 74, 32)];
        cancelBtn.bezelStyle = NSBezelStyleRounded;
        cancelBtn.title = @"取消";
        cancelBtn.target = ctrl;
        cancelBtn.action = @selector(onCancelClicked:);
        cancelBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        [content addSubview:cancelBtn];

        // 不读取浏览器 Cookie，直接复用应用已有存储。
        NSButton* useExistingBtn = [[NSButton alloc] initWithFrame:NSMakeRect(winW - 390, 10, 148, 32)];
        useExistingBtn.bezelStyle = NSBezelStyleRounded;
        useExistingBtn.title = CookieStore::hasCookiesForUrl(pageUrl)
            ? @"使用已保存登录状态"
            : @"匿名提取";
        useExistingBtn.toolTip = @"使用 yt-dlp 解析原始地址，不读取本次网页登录信息";
        useExistingBtn.target = ctrl;
        useExistingBtn.action = @selector(onUseExistingClicked:);
        useExistingBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        [content addSubview:useExistingBtn];
        ctrl.useExistingButton = useExistingBtn;

        // yt-dlp 使用当前网页的登录状态。
        NSButton* completeBtn = [[NSButton alloc] initWithFrame:NSMakeRect(winW - 240, 10, 154, 32)];
        completeBtn.bezelStyle = NSBezelStyleRounded;
        completeBtn.title = @"使用网页登录状态";
        completeBtn.toolTip = @"保存登录 Cookie，然后使用 yt-dlp 提取播放地址";
        completeBtn.target = ctrl;
        completeBtn.action = @selector(onCompleteClicked:);
        completeBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        [content addSubview:completeBtn];
        ctrl.completeButton = completeBtn;

        NSScrollView* panel = [[[NSScrollView alloc] initWithFrame:NSMakeRect(winW-panelWidth,bottomBarH,
            panelWidth,webFrame.size.height)] autorelease];
        panel.autoresizingMask = NSViewMinXMargin | NSViewHeightSizable;
        panel.hasVerticalScroller = YES;
        panel.borderType = NSLineBorder;
        NSTableView* picker = [[NSTableView alloc] initWithFrame:panel.contentView.bounds];
        picker.headerView = nil;
        picker.rowHeight = 84;
        picker.usesAlternatingRowBackgroundColors = YES;
        NSTableColumn* column = [[[NSTableColumn alloc] initWithIdentifier:@"media"] autorelease];
        column.width = panelWidth - 24;
        [picker addTableColumn:column];
        picker.delegate = ctrl;
        picker.dataSource = ctrl;
        picker.target = ctrl;
        picker.action = @selector(chooseCard:);
        picker.doubleAction = @selector(onCaptureClicked:);
        panel.documentView = picker;
        [content addSubview:panel];
        ctrl.streamPicker = picker;
        NSButton* toggle = [NSButton buttonWithTitle:@"媒体列表" target:ctrl action:@selector(togglePanel:)];
        toggle.frame = NSMakeRect(winW-390,50,148,32);
        toggle.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        [content addSubview:toggle];
        ctrl.panelToggle = toggle;
        NSButton* captureBtn = [[NSButton alloc] initWithFrame:NSMakeRect(winW - 240, 50, 154, 32)];
        captureBtn.bezelStyle = NSBezelStyleRounded;
        captureBtn.title = @"播放选中视频";
        captureBtn.keyEquivalent = @"\r";
        captureBtn.toolTip = @"使用当前网页捕获的媒体和登录信息";
        captureBtn.enabled = NO;
        captureBtn.target = ctrl;
        captureBtn.action = @selector(onCaptureClicked:);
        captureBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
        [content addSubview:captureBtn];
        ctrl.captureButton = captureBtn;
        [ctrl refreshCards];
        NSTimer* timer = [NSTimer timerWithTimeInterval:0.15 target:ctrl selector:@selector(pollPreviews:)
            userInfo:nil repeats:YES];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSModalPanelRunLoopMode];

        // ── 加载起始 URL ──
        [webView loadRequest:[NSURLRequest requestWithURL:url]];

        // ── 弹出模态 ──
        [window makeKeyAndOrderFront:nil];
        NSInteger response = [NSApp runModalForWindow:window];
        [timer invalidate];
        ctrl->previews.cancel();
        picker.delegate = nil;
        picker.dataSource = nil;
        picker.target = nil;
        toggle.target = nil;
        ctrl.panelToggle = nil;

        // 隐藏窗口不会停止媒体；退出后必须拆除并释放 WKWebView。
        // 先使迟到 Cookie 回调失效，随后断开委托与控制器引用。
        if (ctrl.pendingResponse == 0) ctrl.pendingResponse = kWebLoginModalCancel;
        [scripts removeScriptMessageHandlerForName:@"fluxCapture"];
        // 取消/关闭同样要先真正停下页面媒体，不能只依赖随后释放对象。
        [webView evaluateJavaScript:@"window.__fluxSuspendMedia ? window.__fluxSuspendMedia() : ''"
                   completionHandler:nil];
        [scripts removeAllUserScripts];
        [webView stopLoading];
        webView.navigationDelegate = nil;
        [webView removeFromSuperview];
        ctrl.webView = nil;
        [webView release];
        [config release];
        [window setDelegate:nil];
        cancelBtn.target = nil;
        useExistingBtn.target = nil;
        completeBtn.target = nil;
        captureBtn.target = nil;
        ctrl.window = nil;
        ctrl.statusLabel = nil;
        ctrl.completeButton = nil;
        ctrl.useExistingButton = nil;
        [statusLabel release];
        [cancelBtn release];
        [useExistingBtn release];
        [completeBtn release];
        [NSObject cancelPreviousPerformRequestsWithTarget:ctrl];
        [NSObject cancelPreviousPerformRequestsWithTarget:picker];
        ctrl.streamPicker = nil;
        ctrl.captureButton = nil;
        [picker release];
        [captureBtn release];
        [window close];
        [window release];

        // 处理返回值
        if (response == kWebLoginModalComplete || response == kWebLoginModalCapture) {
            std::string host = extractHost(pageUrl);
            std::string mediaHost;
            std::string audioHost;
            if (response == kWebLoginModalCapture && !ctrl->selected.videoUrl.empty()) {
                outcome.capturedStream = ctrl->selected;
                if (outcome.capturedStream.originalUrl.empty()) outcome.capturedStream.originalUrl = pageUrl;
                host = extractHost(outcome.capturedStream.originalUrl);
                mediaHost = extractHost(outcome.capturedStream.videoUrl);
                audioHost = extractHost(outcome.capturedStream.audioUrl);
            }
            std::vector<NetscapeCookie> playbackCookies;
            outcome.cookies.reserve(ctrl.readCookies.count);
            for (NSHTTPCookie* c in ctrl.readCookies) {
                bool mediaCookie = (!mediaHost.empty() && cookieRelevant(c, mediaHost)) ||
                    (!audioHost.empty() && cookieRelevant(c, audioHost));
                for (const auto& target : outcome.capturedStream.mediaCookieUrls)
                    mediaCookie = mediaCookie || cookieRelevant(c, extractHost(target));
                for (const auto& q : outcome.capturedStream.qualities)
                    mediaCookie = mediaCookie || cookieRelevant(c, extractHost(q.videoUrl)) ||
                        (!q.audioUrl.empty() && cookieRelevant(c, extractHost(q.audioUrl)));
                if (mediaCookie) playbackCookies.push_back(convertCookie(c));
                if (!cookieRelevant(c, host) && !mediaCookie) continue;
                outcome.cookies.push_back(convertCookie(c));
            }
            outcome.capturedStream.httpCookies = browserCaptureCookies(playbackCookies, outcome.capturedStream.videoUrl);
            outcome.result = WebLoginResult::Completed;
            LOG_INFO("WebLogin: 用户完成登录，读取 cookies "
                     + std::to_string(outcome.cookies.size()) + " 条 host=" + host);
        } else if (response == kWebLoginModalUseExisting) {
            outcome.result = WebLoginResult::UseExistingCookies;
            LOG_INFO("WebLogin: 用户选择不登录，保留已有 Cookie 继续");
        } else if (response == kWebLoginModalFailed) {
            outcome.result = WebLoginResult::Failed;
            outcome.error = "登录窗口加载失败";
        } else {
            outcome.result = WebLoginResult::Cancelled;
            LOG_INFO("WebLogin: 用户取消登录");
        }
        [ctrl release];
    }

    return outcome;
}

} // namespace FluxPlayer
