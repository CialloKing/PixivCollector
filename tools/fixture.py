"""Create a disposable million-page index using a fresh database from the CLI."""
import sqlite3
import subprocess
import sys
from pathlib import Path

cli = Path(sys.argv[1]).resolve(strict=True)
folder = Path(sys.argv[2]).resolve()
folder.mkdir()
config = folder / "settings.json"
config.write_text('{"schemaVersion":1,"window":{"trayClose":false}}')
subprocess.run([cli, "task", "list", "--config", config, "--json"], check=True)
with sqlite3.connect(folder / "data/library.db") as db:
    db.executescript("""
        PRAGMA foreign_keys=ON;
        BEGIN;
        INSERT INTO library_root(id,path,identity,pattern) VALUES(1,'Z:/fixture','synthetic','');
        INSERT INTO scan_run(root_id,generation,state) VALUES(1,1,'ready');
        WITH RECURSIVE seq(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM seq WHERE n<100000)
        INSERT INTO work SELECT n,'pixiv',100000000+n,1700000000000+n,n FROM seq;
        INSERT INTO source_info(work_id,data)
            SELECT id,json_object('pageCount',10,'tags',json_array(
                CASE WHEN id%100=0 THEN '猫' ELSE '插画' END)) FROM work;
        CREATE TEMP TABLE images AS
            WITH RECURSIVE seq(n) AS (VALUES(0) UNION ALL SELECT n+1 FROM seq WHERE n<9)
            SELECT (id-1)*10+n+1 AS i,id,n,external_id||'_p'||n||'.png' AS path FROM work CROSS JOIN seq;
        INSERT INTO page SELECT id,n FROM images;
        INSERT INTO blob_content SELECT i,printf('%064x',i),10000000,'png',800,900 FROM images;
        INSERT INTO file_location(id,root_id,path,path_key,stamp,sidecar,content_id,work_id,page_no,
                                   evidence,title,artist,metadata,seen)
            SELECT i,1,path,path,'stamp'||i,'',i,id,n,'fixture',
                CASE WHEN id%250=0 THEN '夜空' ELSE '风景' END||id,'画師'||id,'',1 FROM images;
        COMMIT;
    """)
    assert db.execute("select count(*),sum(bytes) from blob_content").fetchone() == (1000000, 10**13)
    assert db.execute("select count(*) from file_ref where active=1").fetchone() == (1000000,)
    assert not db.execute("pragma foreign_key_check").fetchone()
