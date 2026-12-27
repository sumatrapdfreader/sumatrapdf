// bun tests/translation-consistency.ts --no-build
import { strict as assert } from "node:assert";
import { audit, commandGroups, validateFixes } from "../cmd/check-translation-consistency.ts";
import { plainLabel, termIssue } from "../cmd/helper/translation-glossary.ts";
import { buildTranslatePrompt } from "../cmd/trans-dl.ts";
import { runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  assert.equal(plainLabel("查找...(&F)"), "查找");
  assert.equal(plainLabel("查找（&F）…"), "查找");
  assert.equal(plainLabel("...&Find"), "Find");
  assert.equal(plainLabel("A && B"), "A & B");
  const groups = commandGroups();
  assert.ok(
    groups.some(
      (g) => g.command === "menuDefEditAnnot" && g.labels.includes("A&nnotations") && g.labels.includes("Annotations"),
    ),
  );
  assert.ok(
    groups.some(
      (g) =>
        g.command === "CmdFindAnnotation" &&
        g.labels.includes("&Find Annotation") &&
        g.labels.includes("Find Annotation"),
    ),
  );
  const fr = new Map([
    ["&Redact", "Caviarder"],
    ["Redact", "Rédiger"],
    ["&Find Annotation", "&Chercher..."],
    ["Find Annotation", "chercher"],
  ]);
  const catalog = new Map([["fr", fr]]);
  assert.deepEqual(
    audit(catalog, groups).map((i) => i.command),
    ["CmdCreateAnnotRedact"],
  );
  assert.equal(termIssue("cn", "A&nnotations", "标注"), "批注");
  assert.equal(termIssue("cn", "A&nnotations", "批注"), undefined);
  assert.equal(termIssue("cn", "Add Comme&nt...", "添加批注..."), "评论");
  assert.equal(termIssue("cn", "User Comment:", "用户注释:"), undefined);
  assert.equal(termIssue("de", "Annotations", "Anmerkungen"), undefined);
  const cn = buildTranslatePrompt(["Find Annotation", "Add Comment"], "cn", new Map([["Annotations", "标注"]]));
  assert.ok(cn.includes("批注") && cn.includes("评论") && !cn.includes("标注"));
  const pl = buildTranslatePrompt(
    ["Delete Annotation"],
    "pl",
    new Map([
      ["Annotations", "Ad&notacje"],
      ["Bookmarks", "Zakładki"],
    ]),
  );
  assert.ok(pl.includes("Adnotacje") && !pl.includes("Zakładki") && !pl.includes("批注"));

  const fix = { lang: "fr", english: "Redact", from: "Rédiger", to: "Caviarder" };
  const keys = new Set(fr.keys());
  assert.deepEqual(validateFixes([fix], catalog, keys), [fix]);
  assert.throws(() => validateFixes([fix, fix], catalog, keys), /duplicate/);
  assert.throws(() => validateFixes([{ ...fix, from: "autre" }], catalog, keys), /changed/);
  assert.throws(() => validateFixes([{ ...fix, to: "&Caviarder" }], catalog, keys), /mnemonic/);
  assert.throws(
    () =>
      validateFixes(
        [{ ...fix, english: "Delete %d annotations", from: "" }],
        catalog,
        new Set(["Delete %d annotations"]),
      ),
    /placeholders/,
  );
  fr.set("Redact", "Caviarder");
  assert.deepEqual(validateFixes([fix], catalog, keys), []);
  assert.deepEqual(audit(catalog, groups), []);
}
if (import.meta.main) await runStandalone(testit);
