#include "LoginView.h"
#include "library/Recognition.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTimer>
#include <QJsonObject>
#include <QLibrary>
#include <QPointer>
#include <QResource>
#include <QUrl>
#include <qt_windows.h>
#include <wrl.h>
#include <WebView2.h>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace
{
constexpr auto loginPage = L"https://accounts.pixiv.net/login";
constexpr auto homePage = L"https://www.pixiv.net/";

// 只从程序目录按需加载。即使便携包缺失加载器，仍能使用离线图库。
template<typename Function>
Function loader(const char *symbol)
{
    static QLibrary library(QCoreApplication::applicationDirPath() + "/WebView2Loader.dll");
    return reinterpret_cast<Function>(library.resolve(symbol));
}

// 登录、恢复和每次同源请求使用同一套身份规则，避免登录后被旧版页面检查误判为过期。
QString viewerScript(bool resolveName)
{
    static const auto script = QString::fromUtf8(QResource(":/scripts/pixiv-viewer.js").uncompressedData());
    return script + (resolveName ? "(true)" : "(false)");
}

QString takeString(LPWSTR value)
{
    const auto result = QString::fromWCharArray(value);
    CoTaskMemFree(value);
    return result;
}

QUrl source(ICoreWebView2 *web)
{
    LPWSTR value = nullptr;
    web->get_Source(&value);
    return QUrl(takeString(value), QUrl::StrictMode);
}
}

bool LoginView::available()
{
    LPWSTR version = nullptr;
    const auto get = loader<decltype(&GetAvailableCoreWebView2BrowserVersionString)>(
        "GetAvailableCoreWebView2BrowserVersionString");
    const bool ok = get && SUCCEEDED(get(nullptr, &version));
    return !takeString(version).isEmpty() && ok;
}

bool LoginView::allowed(const QUrl &url)
{
    return url.isValid() && url.scheme() == "https" && url.port(443) == 443 && url.userInfo().isEmpty()
        && (url.host() == "accounts.pixiv.net" || url.host() == "www.pixiv.net");
}

struct LoginView::Browser
{
    QPointer<LoginView> owner;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2_18> web;
    ComPtr<ICoreWebView2Profile2> profile;
    Mode mode = Login;
    quint64 navigation = 0;
    enum class Check
    {
        Waiting, Running, Done
    };
    Check check = Check::Waiting;
    bool clearing = false;
    bool ready = false;
    bool initialized = false;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    ~Browser()
    {
        if (controller)
        {
            controller->Close();
        }
        profile.Reset();
        web.Reset();
        controller.Reset();
        if (SUCCEEDED(com))
        {
            CoUninitialize();
        }
    }

    void failure(const QString &message = "无法初始化 WebView2。请检查本机目录和 Evergreen 运行时。")
    {
        if (mode == Logout)
        {
            emit owner->cleared(false);
        }
        else
        {
            emit owner->failed(message);
        }
    }

    void resize()
    {
        if (controller)
        {
            RECT bounds = RECT();
            GetClientRect(reinterpret_cast<HWND>(owner->winId()), &bounds);
            controller->put_Bounds(bounds);
        }
    }

    void clear()
    {
        if (clearing)
        {
            return;
        }
        clearing = true;
        ready = false;
        const auto done = Callback<ICoreWebView2ClearBrowsingDataCompletedHandler>(
            [view = owner](HRESULT result) -> HRESULT
        {
            if (view)
            {
                auto &browser = *view->browser_;
                browser.clearing = false;
                if (browser.mode == Logout)
                {
                    emit view->cleared(SUCCEEDED(result));
                }
                else if (FAILED(result))
                {
                    browser.failure("无法清理旧登录数据，请在账号管理中重试退出。");
                }
                else
                {
                    browser.navigate(loginPage);
                }
            }
            return S_OK;
        });
        if (!profile || FAILED(profile->ClearBrowsingDataAll(done.Get())))
        {
            clearing = false;
            failure("浏览数据清理失败。");
        }
    }

    void navigate(LPCWSTR page)
    {
        // 清理全部浏览数据也会重置配置，在首次加载页面前重新禁用自动保存。
        ComPtr<ICoreWebView2Settings> settings;
        ComPtr<ICoreWebView2Settings4> privacy;
        if (mode != Logout && (FAILED(web->get_Settings(&settings)) || FAILED(settings.As(&privacy))
            || FAILED(privacy->put_IsPasswordAutosaveEnabled(FALSE))
            || FAILED(privacy->put_IsGeneralAutofillEnabled(FALSE))))
        {
            failure("无法关闭浏览器的自动填充，请更新 WebView2 后重试。");
            return;
        }
        ready = true;
        if (FAILED(web->Navigate(page)))
        {
            failure("无法打开 Pixiv，请检查系统网络和 WebView2。");
        }
    }

    void completed(ICoreWebView2NavigationCompletedEventArgs *args)
    {
        BOOL ok = FALSE;
        UINT64 id = 0;
        args->get_NavigationId(&id);
        args->get_IsSuccess(&ok);
        if (id != navigation || !ready)
        {
            return;
        }
        const auto url = source(web.Get());
        if (mode == Logout)
        {
            if (ok && url == QUrl("about:blank"))
            {
                clear();
            }
            else
            {
                failure();
            }
            return;
        }
        if (!ok && mode == Login && allowed(url))
        {
            // 手动刷新或跳转也会取消旧导航，不能因此清空刚建立的登录会话。
            if (check != Check::Running)
            {
                check = Check::Done;
                emit owner->status("页面加载中断，请检查网络后点击「核对身份」重试。");
            }
            return;
        }
        if (!ok || !allowed(url))
        {
            failure("网页未能安全加载，请检查系统网络后重试。");
            return;
        }
        if (url.host() != "www.pixiv.net")
        {
            if (mode == Restore)
            {
                failure("登录已过期，请重新登录。");
            }
            return;
        }
        beginCheck(id);
    }

    bool checking(quint64 id) const
    {
        if (!ready || mode == Logout || navigation != id)
        {
            return false;
        }
        // 同一文档可通过 history.replaceState 改变路径，不应丢掉这一轮核对。
        const auto page = source(web.Get());
        return allowed(page) && page.host() == "www.pixiv.net";
    }

    void beginCheck(quint64 id)
    {
        if (check == Check::Waiting && checking(id))
        {
            check = Check::Running;
            emit owner->status("www.pixiv.net · 正在核对登录账号…");
            identify(id, 0);
        }
    }

    void identify(quint64 id, int attempt)
    {
        if (!checking(id))
        {
            return;
        }
        const auto done = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [view = owner, id, attempt](HRESULT result, LPCWSTR json) -> HRESULT
        {
            if (!view)
            {
                return S_OK;
            }
            auto &browser = *view->browser_;
            if (!browser.checking(id))
            {
                return S_OK;
            }
            const auto data = SUCCEEDED(result) && json
                ? QJsonDocument::fromJson(QString::fromWCharArray(json).toUtf8()).object() : QJsonObject();
            const auto uid = data.value("id").toString();
            // 网页导航完成时，前端状态或昵称可能还没准备好。重试只读取当前文档。
            const bool pending = data.value("pending").toBool();
            const bool guest = data.value("guest").toBool();
            if (attempt < 16 && (pending || (!guest && uid.isEmpty())))
            {
                QTimer::singleShot(250, view, [view, id, attempt]()
                {
                    view->browser_->identify(id, attempt + 1);
                });
            }
            else if (validPid(uid))
            {
                browser.ready = false;
                emit view->identity(uid, data.value("name").toString());
            }
            else if (browser.mode == Restore)
            {
                browser.failure(guest ? "登录已过期，请重新登录。" : "暂时无法确认身份，请重新验证。");
            }
            else
            {
                browser.check = Check::Done;
                emit view->status(guest ? "www.pixiv.net · 请完成登录后点击「核对身份」。"
                    : "www.pixiv.net · 暂时无法读取当前账号，请点击「核对身份」重试。");
            }
            return S_OK;
        });
        if (FAILED(web->ExecuteScript(viewerScript(true).toStdWString().c_str(), done.Get())))
        {
            failure("网页未能返回账号身份。");
        }
    }

    bool initialize(ICoreWebView2Controller *control)
    {
        controller = control;
        ComPtr<ICoreWebView2> base;
        ComPtr<ICoreWebView2Controller4> drag;
        ComPtr<ICoreWebView2Settings> settings;
        ComPtr<ICoreWebView2Profile> current;
        if (FAILED(controller->get_CoreWebView2(&base)) || FAILED(base.As(&web))
            || FAILED(controller.As(&drag)) || FAILED(drag->put_AllowExternalDrop(FALSE))
            || FAILED(web->get_Profile(&current)) || FAILED(current.As(&profile))
            || FAILED(web->get_Settings(&settings))
            || FAILED(settings->put_AreHostObjectsAllowed(FALSE))
            || FAILED(settings->put_IsWebMessageEnabled(FALSE))
            || FAILED(settings->put_AreDevToolsEnabled(FALSE))
            || FAILED(settings->put_AreDefaultContextMenusEnabled(FALSE))
            || FAILED(settings->put_IsStatusBarEnabled(FALSE)))
        {
            return false;
        }
        const auto starting = Callback<ICoreWebView2NavigationStartingEventHandler>(
            [view = owner](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT
        {
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            const QUrl url(takeString(uri), QUrl::StrictMode);
            if (!view || !view->browser_->ready
                || (view->browser_->mode == Logout ? url != QUrl("about:blank") : !allowed(url)))
            {
                args->put_Cancel(TRUE);
                if (view && view->browser_->mode == Login)
                {
                    emit view->status("已阻止离开 Pixiv 官方网站。");
                }
                return S_OK;
            }
            args->get_NavigationId(&view->browser_->navigation);
            view->browser_->check = Check::Waiting;
            if (view->browser_->mode == Login)
            {
                emit view->status(url.host() + " · 请在官方网页内完成验证。");
            }
            return S_OK;
        });
        // 首页图片和广告可能长时间未完成，文档解析完即可核对。整页完成事件只作兜底。
        const auto parsed = Callback<ICoreWebView2DOMContentLoadedEventHandler>(
            [view = owner](ICoreWebView2 *, ICoreWebView2DOMContentLoadedEventArgs *args) -> HRESULT
        {
            UINT64 id = 0;
            if (view && SUCCEEDED(args->get_NavigationId(&id)))
            {
                view->browser_->beginCheck(id);
            }
            return S_OK;
        });
        const auto finished = Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [view = owner](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT
        {
            if (view)
            {
                view->browser_->completed(args);
            }
            return S_OK;
        });
        EventRegistrationToken token;
        return SUCCEEDED(web->add_NavigationStarting(starting.Get(), &token))
            && SUCCEEDED(web->add_DOMContentLoaded(parsed.Get(), &token))
            && SUCCEEDED(web->add_NavigationCompleted(finished.Get(), &token))
            && SUCCEEDED(web->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args)
                {
                    return args->put_Handled(TRUE);
                }).Get(), &token))
            && SUCCEEDED(web->add_DownloadStarting(Callback<ICoreWebView2DownloadStartingEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *args)
                {
                    return args->put_Cancel(TRUE);
                }).Get(), &token))
            && SUCCEEDED(web->add_LaunchingExternalUriScheme(Callback<ICoreWebView2LaunchingExternalUriSchemeEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2LaunchingExternalUriSchemeEventArgs *args)
                {
                    return args->put_Cancel(TRUE);
                }).Get(), &token))
            && SUCCEEDED(web->add_PermissionRequested(Callback<ICoreWebView2PermissionRequestedEventHandler>(
                [](ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *args)
                {
                    return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                }).Get(), &token));
    }
};

LoginView::LoginView(QWidget *parent) : QWidget(parent), browser_(std::make_unique<Browser>())
{
    setAttribute(Qt::WA_NativeWindow);
    browser_->owner = this;
}

LoginView::~LoginView() = default;

void LoginView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    browser_->resize();
}

void LoginView::read(const QUrl &url, const QString &uid)
{
    if (browser_->mode != Restore || browser_->ready || !browser_->web || !validPid(uid)
        || url.host() != "www.pixiv.net" || !allowed(url)
        || !(url.path().startsWith("/ajax/") || url.path() == "/ranking.php"))
    {
        emit response(QJsonObject(), 401, 0);
        return;
    }
    // 登录材料始终留在已验证账号的 WebView2 内。仅发起同源只读请求，不跟随跳转。
    QJsonArray args;
    args.append(url.toString(QUrl::FullyEncoded));
    args.append(uid);
    const auto script = QString::fromUtf8(R"JS((([url,uid]) => {
        const viewer = %1;
        if (viewer?.id !== uid) return {status:401};
        window.__pixivCollectorResult = null;
        fetch(url, {credentials:"same-origin", mode:"same-origin", redirect:"error",
                    cache:"no-store", signal:AbortSignal.timeout(25000)})
            .then(async response => {
                const after = response.headers.get("retry-after");
                const delay = Number(after) || Math.ceil((Date.parse(after)-Date.now())/1000) || 0;
                if (response.status !== 200) return {status:response.status,delay};
                if (Number(response.headers.get("content-length")) > 8388608) return {status:413};
                const text = await response.text();
                if (text.length > 8388608) return {status:413};
                try { return {status:200,data:JSON.parse(text)}; }
                catch { return {status:422}; }
            }).catch(e => ({status:e.name === "TimeoutError" ? 408 : 0}))
            .then(value => window.__pixivCollectorResult = value);
        return {waiting:true};
    })(%2))JS").arg(viewerScript(false), QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
    evaluate(script);
}

void LoginView::bookmark(const QString &uid, const QString &pid, bool hidden)
{
    if (browser_->mode != Restore || browser_->ready || !browser_->web || !validPid(uid) || !validPid(pid))
    {
        emit response(QJsonObject(), 401, 0);
        return;
    }
    // 入口不接受 URL、请求头或脚本。凭据与防伪令牌始终留在对应账号的网页中。
    static const auto script = QString::fromUtf8(QResource(":/scripts/pixiv-bookmark.js").uncompressedData());
    QJsonArray args;
    args.append(uid);
    args.append(pid);
    args.append(hidden);
    evaluate(script + "(" + viewerScript(false) + ","
        + QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)) + ")");
}

void LoginView::evaluate(const QString &script)
{
    const auto page = source(browser_->web.Get());
    if (!allowed(page) || page.host() != "www.pixiv.net")
    {
        emit response(QJsonObject(), 401, 0);
        return;
    }
    const auto done = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
        [view = browser_->owner, page](HRESULT result, LPCWSTR json) -> HRESULT
    {
        if (!view || !view->browser_->web || source(view->browser_->web.Get()) != page)
        {
            return S_OK;
        }
        const auto value = SUCCEEDED(result) && json
            ? QJsonDocument::fromJson(QString::fromWCharArray(json).toUtf8()).object() : QJsonObject();
        if (value.value("waiting").toBool())
        {
            QTimer::singleShot(120, view, [view]()
            {
                view->evaluate("window.__pixivCollectorResult || {waiting:true}");
            });
        }
        else
        {
            emit view->response(value.value("data").toObject(), value.value("status").toInt(422),
                value.value("delay").toInt());
        }
        return S_OK;
    });
    if (FAILED(browser_->web->ExecuteScript(script.toStdWString().c_str(), done.Get())))
    {
        emit response(QJsonObject(), 408, 0);
    }
}

void LoginView::start(const QString &folder, Mode mode)
{
    browser_->mode = mode;
    // 所有异步回调只持有弱引用，关闭窗口后不再处理迟到的网页结果。
    const auto done = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        [view = browser_->owner](HRESULT result, ICoreWebView2Controller *control) -> HRESULT
    {
        if (!view)
        {
            return S_OK;
        }
        auto &browser = *view->browser_;
        if (FAILED(result) || !control || !browser.initialize(control))
        {
            browser.failure();
            return S_OK;
        }
        browser.initialized = true;
        browser.resize();
        control->put_IsVisible(browser.mode == Login);
        if (browser.mode == Restore)
        {
            browser.navigate(homePage);
        }
        else
        {
            // 手动登录从空白配置开始，禁止借用退出未完成或未绑定的旧会话。
            browser.clear();
        }
        return S_OK;
    });
    const auto created = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [view = browser_->owner, folder, done](HRESULT result, ICoreWebView2Environment *environment) -> HRESULT
    {
        if (!view)
        {
            return S_OK;
        }
        ComPtr<ICoreWebView2Environment7> info;
        LPWSTR path = nullptr;
        if (SUCCEEDED(result) && environment && SUCCEEDED(environment->QueryInterface(IID_PPV_ARGS(&info))))
        {
            info->get_UserDataFolder(&path);
        }
        // 系统策略可能覆盖指定的目录。核实后才能加载网页或执行清理。
        const auto actual = takeString(path);
        if (actual.isEmpty() || QDir(actual) != QDir(folder)
            || FAILED(environment->CreateCoreWebView2Controller(reinterpret_cast<HWND>(view->winId()), done.Get())))
        {
            view->browser_->failure();
        }
        return S_OK;
    });
    const auto path = QDir::toNativeSeparators(folder).toStdWString();
    const auto create = loader<decltype(&CreateCoreWebView2EnvironmentWithOptions)>(
        "CreateCoreWebView2EnvironmentWithOptions");
    if (FAILED(browser_->com) || !create || !QDir::isAbsolutePath(folder) || !QDir().mkpath(folder)
        || FAILED(create(nullptr, path.c_str(), nullptr, created.Get())))
    {
        browser_->failure();
    }
}

void LoginView::checkIdentity()
{
    if (browser_->mode != Login || !browser_->ready || browser_->check == Browser::Check::Running)
    {
        return;
    }
    // 主页脚本仍在加载时直接核对，重复刷新会让慢速连接一直等不到文档就绪。
    if (browser_->check == Browser::Check::Waiting && browser_->checking(browser_->navigation))
    {
        browser_->beginCheck(browser_->navigation);
    }
    else
    {
        browser_->navigate(homePage);
    }
}

void LoginView::discard()
{
    auto &browser = *browser_;
    browser.mode = Logout;
    if (!browser.initialized)
    {
        // 还没有加载登录页，不宣称已清空此目录中可能存在的旧数据。
        emit cleared(false);
    }
    else if (!browser.clearing)
    {
        // 先卸载登录页，避免脚本在清理回调后重新写入站点数据。
        browser.controller->put_IsVisible(FALSE);
        browser.navigate(L"about:blank");
    }
}
