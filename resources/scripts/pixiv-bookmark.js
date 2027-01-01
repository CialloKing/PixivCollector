// 调用方只传已核验的身份、作品及公开性。仅把提交结果返回宿主。
((viewer, [uid, pid, hidden]) => {
    if (location.origin !== "https://www.pixiv.net" || viewer?.id !== uid) return {status:401};
    if (!/^[1-9][0-9]{0,39}$/.test(pid) || typeof hidden !== "boolean") return {status:400};

    // 新版首页将用户数据序列化在 Next.js 状态中。旧页面可能使用 meta 或内联脚本。
    const page = document.getElementById("__NEXT_DATA__")?.textContent;
    const meta = document.getElementById("meta-global-data")?.content;
    const token = page?.replace(/\\"/g, '"').match(/"token"\s*:\s*"(\w{32})"/)?.[1]
        || meta?.match(/"token"\s*:\s*"(\w{32})"/)?.[1]
        || document.head?.innerHTML.match(/pixiv\.context\.token\s*=\s*"(\w{32})"/)?.[1];
    if (!token) return {status:412};

    window.__pixivCollectorResult = null;
    fetch("/ajax/illusts/bookmarks/add", {
        method:"POST", credentials:"same-origin", mode:"same-origin", redirect:"error",
        cache:"no-store", signal:AbortSignal.timeout(25000),
        headers:{"Accept":"application/json", "Content-Type":"application/json; charset=utf-8", "x-csrf-token":token},
        body:JSON.stringify({illust_id:pid, restrict:hidden ? 1 : 0, comment:"", tags:[]})
    }).then(async response => {
        const after = response.headers.get("retry-after");
        const delay = Number(after) || Math.ceil((Date.parse(after)-Date.now())/1000) || 0;
        if (response.status !== 200) return {status:response.status, delay};
        const result = await response.json();
        return {status:200, data:{error:result?.error !== false}};
    }).catch(e => ({status:e.name === "TimeoutError" ? 408 : 0}))
      .then(value => window.__pixivCollectorResult = value);
    return {waiting:true};
})
