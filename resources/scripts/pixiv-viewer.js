// 仅在 Pixiv 主站的顶层文档中运行。宿主只接收登录者的 UID、昵称和核对状态。
(resolveName => {
    if (location.origin !== "https://www.pixiv.net") return null;

    function parse(value) {
        if (typeof value !== "string") return value;
        try { return JSON.parse(value); }
        catch { return null; }
    }

    const props = parse(document.getElementById("__NEXT_DATA__")?.textContent)?.props?.pageProps;
    const ga = props?.gaUserData;
    const state = parse(props?.serverSerializedPreloadedState);
    const self = state?.userData?.self;
    const legacy = parse(document.getElementById("meta-global-data")?.content)?.userData;
    const layer = window.dataLayer?.[0];
    if (props?.isLoggedIn === false || ga?.login === false || layer?.login === "no" || legacy === null) {
        return {guest: true};
    }

    // users 也含当前页面的画师和推荐用户，不能用它推断身份。多个身份来源必须一致。
    const ids = new Set();
    for (const value of [self?.id, self?.userId, typeof self === "object" ? null : self,
                         ga?.userId, layer?.login === "yes" ? layer.user_id : null, legacy?.id]) {
        if (value == null || value === "") continue;
        if (typeof value !== "string" && !Number.isSafeInteger(value)) return null;
        if (!/^[1-9][0-9]{0,39}$/.test(String(value))) return null;
        ids.add(String(value));
    }
    if (ids.size !== 1) return null;

    const [id] = ids;
    if (!resolveName) return {id};

    const display = value => typeof value === "string" ? value.trim().slice(0, 80) : "";
    const user = state?.userData?.users?.[id];
    const name = display(self?.name) || display(user?.name) || display(legacy?.name);
    if (name) return {id, name};

    // 页面只给 UID 时才补查昵称。公开资料不能证明登录身份，也不能替换已确认的 UID。
    let profile = window.__pixivCollectorProfile;
    if (profile?.id !== id) {
        profile = {id, pending: true, name: ""};
        window.__pixivCollectorProfile = profile;
        fetch("/ajax/user/" + id + "?full=0", {
            credentials: "same-origin", mode: "same-origin", redirect: "error",
            cache: "no-store", signal: AbortSignal.timeout(3000)
        }).then(response => response.ok ? response.json() : null).then(data => {
            if (data?.error === false && String(data.body?.userId) === id) {
                profile.name = display(data.body.name);
            }
        }).catch(() => {}).finally(() => { profile.pending = false; });
    }
    return {id, name: display(profile.name), pending: profile.pending === true};
})
