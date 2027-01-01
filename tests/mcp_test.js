// 直接用发行版入口和临时图库，覆盖管道分帧、资源、权限及写入后的重新读取。
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {execFileSync} = require("node:child_process");
const dir = fs.mkdtempSync(path.join(require("node:os").tmpdir(), "pixiv-mcp-"));
const config = ["--config", path.join(dir, "settings.json")];
const run = (args, input) => execFileSync(process.argv[2], [...args, ...config], {input, encoding:"utf8", timeout:15000});
const request = (method, params = {}) => ({jsonrpc:"2.0", method, params});
const tool = (name, args = {}) => request("tools/call", {name, arguments:args});

function call(write, ...messages) {
    const frames = [request("initialize", {protocolVersion:"2025-11-25"}), request("notifications/initialized"), ...messages];
    const input = frames.map((m, id) => JSON.stringify(id === 1 ? m : {...m, id})).join("\n") + "\n";
    const replies = run(write ? ["mcp","serve","--allow-write"] : ["mcp","serve"], input).trim().split("\n").map(JSON.parse);
    assert.equal(replies.length, messages.length + 1);
    assert.equal(replies.shift().result.protocolVersion, "2025-11-25");
    return replies.map(r => r.error || r.result.structuredContent || r.result);
}

try {
    const root = path.join(dir, "图片");
    fs.mkdirSync(root);
    const png = Buffer.from("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=", "base64");
    fs.writeFileSync(path.join(root, "123_p0.png"), png);
    run(["library","scan","--root",root,"--json"]);
    const [catalog, denied, invalid, found, resource] = call(false, request("tools/list"), tool("work_update"),
        tool("work_search", {limit:0}), tool("work_search", {query:"pid:123"}), request("resources/read", {uri:"pixivcollector://works/1"}));
    assert.ok(catalog.tools.every(t => t.annotations.readOnlyHint));
    assert.equal(denied.code, -32602);
    assert.equal(invalid.code, 2);
    assert.equal(found.items[0].pid, "123");
    assert.equal(JSON.parse(resource.contents[0].text).id, found.items[0].id);

    const update = tool("work_update", {id:1, if_revision:0, rating:4, request_id:"rate.1"});
    const [saved, replay, stale, current, refused, scan] = call(true, update, update,
        tool("work_update", {id:1, if_revision:0, favorite:true}), tool("work_get", {id:1}),
        tool("library_scan", {id:1, root:dir}), tool("library_scan", {id:1}));
    assert.equal(saved.revision, 1);
    assert.deepEqual(replay, saved);
    assert.equal(stale.code, 3);
    assert.equal(current.rating, 4);
    assert.equal(current.favorite, false);
    assert.equal(refused.code, 2);
    assert.equal(scan.code, 0);
} finally {
    fs.rmSync(dir, {recursive:true, force:true});
}
