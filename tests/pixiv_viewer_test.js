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
assert.equal(viewer(true).guest, true);
location.origin = "https://accounts.pixiv.net";
assert.equal(viewer(true), null);
