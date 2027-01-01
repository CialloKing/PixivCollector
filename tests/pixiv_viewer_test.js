// 直接运行打包的表达式，避免测试替身继续假设官网只有旧版 meta 标签。
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const source = fs.readFileSync(__dirname + "/../resources/scripts/pixiv-viewer.js", "utf8");
const pageProps = {isLoggedIn: true, gaUserData: {login: true, userId: "123"}};
const userData = {self: {id: "123", name: "本人"}, users: {555: {name: "画师"}}};
const document = {
    getElementById(key) {
        if (key !== "__NEXT_DATA__") return null;
        pageProps.serverSerializedPreloadedState = JSON.stringify({userData});
        return {textContent: JSON.stringify({props: {pageProps}})};
    }
};
const location = {origin: "https://www.pixiv.net"};
const viewer = vm.runInNewContext(source, {location, document, window: {}});

assert.equal(viewer(true).name, "本人");
assert.equal(viewer(false).id, "123");
userData.self.id = "555";
assert.equal(viewer(false), null);
userData.self = null;
assert.equal(viewer(false).id, "123");
pageProps.isLoggedIn = false;
assert.equal(viewer(false).guest, true);
location.origin = "https://accounts.pixiv.net";
assert.equal(viewer(true), null);

async function checkSelf(userData, expected) {
    const calls = [];
    const identify = vm.runInNewContext(source, {
        document, location: {origin: "https://www.pixiv.net"}, window: {}, AbortSignal,
        async fetch(url) {
            calls.push(url);
            return {ok: true, json: async () => ({userData, token: "unused"})};
        }
    });
    assert.equal(identify(true).pending, true);
    assert.equal(identify(true).pending, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(JSON.parse(JSON.stringify(identify(true))), expected);
    assert.equal(identify(false)?.id, expected?.id);
    assert.deepEqual(calls, ["/ajax/user/self"]);
}

async function checkBookmark() {
    const bookmark = fs.readFileSync(__dirname + "/../resources/scripts/pixiv-bookmark.js", "utf8");
    const calls = [];
    const window = {};
    const context = {window, document, location: {origin:"https://www.pixiv.net"}, AbortSignal,
        async fetch(url, init) {
            calls.push({url, init});
            return {status:200, headers:new Map(), json:async () => ({error:false, token:"unused"})};
        }
    };
    const submit = uid => vm.runInNewContext(bookmark + "(" + source + '(false),["' + uid + '","12",true])', context);
    assert.equal(submit("555").status, 401);
    assert.equal(submit("123").status, 412);
    assert.equal(calls.length, 0);
    userData.token = "a".repeat(32);
    assert.equal(submit("123").waiting, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(calls.length, 1);
    const {url, init} = calls[0];
    assert.equal(url, "/ajax/illusts/bookmarks/add");
    assert.equal(init.method, "POST");
    assert.equal(init.headers["x-csrf-token"], userData.token);
    assert.deepEqual(JSON.parse(init.body), {illust_id:"12", restrict:1, comment:"", tags:[]});
    assert.deepEqual(JSON.parse(JSON.stringify(window.__pixivCollectorResult)), {status:200, data:{error:false}});
}

(async () => {
    await checkSelf(null, {guest: true});
    await checkSelf({id: "555", name: "其他人"}, null);
    delete pageProps.gaUserData;
    await checkSelf({id: 123, name: "本人"}, {id: "123", name: "本人"});
    delete pageProps.isLoggedIn;
    userData.self = {id:"123"};
    await checkBookmark();
    userData.self = null;
    await checkSelf({id: "123", name: "本人"}, {id: "123", name: "本人"});
})();
