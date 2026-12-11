import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { registerHooks } from "node:module";
import test from "node:test";
import { glmPlanServices, resolveAccountService } from "../src/account-service.ts";
import { deviceCardLayouts, deviceProviderLayouts } from "../src/device-card-defaults-data.ts";
import { resolveDraftLayouts } from "../src/device-layouts.ts";
import {
  accessOnlyProvider, canRenew, defaultDeployment, deliveryFor, deviceProviders,
  extendedProvider, providers, type Provider,
} from "../src/model/providers.ts";
import { credentialHosts, loginKind, platformNames } from "../src/platforms.ts";

// Load the actual Vite script map under Node, without building or writing files.
async function loadRuntime() {
  const hooks = registerHooks({
    load(url, context, next) {
      if (!url.endsWith(".lua?raw")) return next(url, context);
      const source = readFileSync(new URL(url), "utf8");
      return { shortCircuit: true, format: "module", source: "export default " + JSON.stringify(source) };
    },
  });
  try {
    return await import("../src/provider-runtime.ts");
  } finally {
    hooks.deregister();
  }
}

const { scripts, defaultHosts } = await loadRuntime();
const read = (path: string) => readFileSync(new URL("../../" + path, import.meta.url), "utf8");
const auth = read("desktop/src-tauri/src/provider_auth.rs");
const query = read("firmware/components/management/query_service.c");
const extended = providers.filter(extendedProvider);

function section(source: string, pattern: RegExp) {
  const found = source.match(pattern);
  assert.ok(found, "Missing source declaration " + pattern);
  return found[1];
}

function ids(source: string) {
  return Array.from(source.matchAll(/"([\w-]+)"/g), m => m[1]);
}

function sameMembers(actual: readonly string[], expected: readonly string[], label: string) {
  assert.deepEqual([...actual].sort(), [...expected].sort(), label);
}

test("desktop, Rust and firmware register the same 21 providers", () => {
  assert.equal(providers.length, 21);
  assert.equal(extended.length, 11);
  sameMembers(deviceProviders, providers, "device support");
  sameMembers(Object.keys(scripts), providers, "script map");
  sameMembers(Object.keys(platformNames), providers, "display names");
  const accounts = read("desktop/src-tauri/src/accounts.rs");
  const device = section(accounts, /fn device_provider\([^]*?\{([^]*?)\n}/);
  assert.match(device, /provider_auth::supported\(p\)\s*\|\|/);
  const additions = ids(section(auth, /fn supported\([^]*?\{([^]*?)\n}/));
  sameMembers(additions, extended, "Rust extensions");
  sameMembers([...ids(device), ...additions], providers, "Rust device providers");
  const brands = section(read("firmware/components/card_layout/card_layout.c"), /brands\[\]\s*=\s*\{([^]*?)\};/);
  const entries = [...brands.matchAll(/\{\s*"([\w-]+)",\s*"([^"]+)"\s*}/g)];
  sameMembers(entries.map(m => m[1]), providers, "firmware brands");
  assert.deepEqual(Object.fromEntries(entries.map(m => [m[1], m[2]])), { ...platformNames, "openai-usage": "OpenAI" });
});

test("desktop and firmware pin the same audited extension scripts within the shared byte limit", () => {
  const cmake = read("firmware/cmake/openai_usage.cmake");
  const limit = Number(section(read("shared/runtime/aqm_runtime.h"), /#define\s+AQM_SCRIPT_MAX\s+(\d+)/));
  assert.equal(Number(section(cmake, /if\(size GREATER (\d+)\)/)), limit);
  const builtins = section(query, /builtins\[\]\s*=\s*\{([^]*?)\};/);
  const c = [...builtins.matchAll(/\{\s*"([\w-]+)",\s*builtin_(\w+)\s*}/g)];
  sameMembers(c.map(m => m[1]), extended, "firmware pinned providers");
  const embedded = section(cmake, /foreach\(provider IN ITEMS ([^)]+)\)/).trim().split(/\s+/);
  sameMembers(embedded, [...new Set(c.map(m => m[2]))], "embedded sources");
  assert.ok(cmake.includes("desktop/providers/${provider}.lua"));
  assert.ok(cmake.includes("shared/runtime/openai-usage.lua"));
  assert.match(query, /extended_script\(account\.provider\)/);
  assert.match(query, /\?\s*openai_usage_script\s*:\s*pinned/);
  const bind = section(auth, /fn bind_query\(([^]*?)\n}/);
  const arms = [...bind.matchAll(/((?:"[\w-]+"\s*\|?\s*)+)=>\s*include_str!\("\.\.\/\.\.\/providers\/([\w-]+)\.lua"\)/g)];
  const rust = arms.flatMap(m => ids(m[1]).map(p => [p, m[2]]));
  sameMembers(rust.map(([p]) => p), extended, "Rust pinned providers");
  const sources = Object.fromEntries(c.map(m => [m[1], m[2]]));
  assert.deepEqual(Object.fromEntries(rust), sources);
  for (const p of providers) {
    const path = p === "openai-usage" ? "shared/runtime/openai-usage.lua" : "desktop/providers/" + (sources[p] ?? p) + ".lua";
    assert.equal(scripts[p], read(path), p);
    const bytes = Buffer.byteLength(scripts[p]);
    assert.ok(bytes > 0 && bytes <= limit, p + " script bytes " + bytes);
    const windowsBytes = Buffer.byteLength(scripts[p].replace(/\r?\n/g, "\r\n"));
    assert.ok(windowsBytes <= limit, p + " script bytes after CRLF checkout " + windowsBytes);
  }
});

test("renewal requires Lua ownership checks and durable commit, extensions default to opt-in", () => {
  for (const p of providers) {
    assert.equal(canRenew(p), /ctx\.commit_credentials\s*\(/.test(scripts[p]), p);
    assert.equal(canRenew(p), /\brefresh_owner\b/.test(scripts[p]), p);
    assert.equal(accessOnlyProvider(p), !canRenew(p) && loginKind(p) !== "key", p);
    assert.equal(defaultDeployment(p), !extendedProvider(p) && p !== "openai-usage", p);
    assert.equal(deliveryFor(p), p === "copilot" ? "snapshot" : accessOnlyProvider(p) ? "access" : "direct", p);
  }
});

const rustHosts = section(auth, /fn device_hosts\(([^]*?)\n}/);
function literalHosts(p: Provider) {
  return [...new Set(Array.from(scripts[p].matchAll(/https:\/\/([a-z0-9.-]+\.[a-z]{2,})/g), m => m[1]))];
}

test("query and renewal endpoints match the desktop and Rust host lists", () => {
  for (const p of providers) {
    if (p === "kiro" || p.startsWith("trae")) continue;
    const hosts = defaultHosts(p);
    const urls = literalHosts(p);
    if (p === "newapi" || p === "sub2api" || p === "deepseek") {
      assert.match(scripts[p], /\.base_url\b/);
      assert.deepEqual(resolveAccountService(p, "https://instance.example", {}).hosts, ["instance.example"]);
    }
    if (p === "glm-coding-plan") {
      const choices = glmPlanServices.map(({ url }) => resolveAccountService(p, url, {}).hosts![0]);
      sameMembers(urls, choices, p);
      assert.deepEqual(hosts, [choices[0]]);
      continue;
    }
    if (scripts[p] === scripts.codebuddy) {
      const mapping = section(scripts[p], /local hosts\s*=\s*\{([^}]+)}/);
      const pairs = [...mapping.matchAll(/(?:\["([\w-]+)"\]|(\w+))\s*=\s*"([^"]+)"/g)];
      urls.push(Object.fromEntries(pairs.map(m => [m[1] ?? m[2], m[3]]))[p]);
    }
    sameMembers(urls, hosts, p);
    if (extendedProvider(p)) {
      const arm = rustHosts.split('"' + p + '" =>')[1].split("\n")[0];
      const allowed = Array.from(arm.matchAll(/"([\w.-]+\.[a-z]+)"/g), m => m[1]);
      sameMembers(allowed, hosts, p);
    }
  }
});

test("Trae products allow exactly one matching regional query host", () => {
  const routeTables = section(scripts.trae, /local routes\s*=\s*cn and ([^\n]+)/);
  const routes = [...routeTables.matchAll(/(?:\["([\w-]+)"\]|(\w+))\s*=\s*"([^"]+)"/g)];
  assert.equal(routes.length, 6);
  for (const p of providers.filter(p => p.startsWith("trae"))) {
    assert.deepEqual(literalHosts(p), [], p);
    const hosts = new Set<string>();
    for (const [, key, name, host] of routes) {
      const region = key ?? name;
      const allowed = region.startsWith("CN") === p.endsWith("-cn");
      const rust = rustHosts.split("\n").find(line => line.includes('"' + region + '"') && line.includes("Some("));
      assert.ok(rust?.includes('=> "' + host + '"') && rust.includes("(" + region.startsWith("CN") + ","), region);
      const actual = credentialHosts(p, { routing_region: region }, defaultHosts(p));
      assert.deepEqual(actual, allowed ? [host] : [], p + " " + region);
      if (allowed) hosts.add(host);
    }
    sameMembers([...hosts], defaultHosts(p), p);
  }
});

test("Kiro binds runtime and identity regions independently and stays within eight hosts", () => {
  const regions = ids(section(auth, /fn kiro_region\(([^]*?)\n}/));
  const luaRegions = Array.from(scripts.kiro.matchAll(/\['([\w-]+)'\]\s*=\s*true/g), m => m[1]);
  sameMembers(luaRegions, regions, "Kiro regions");
  const legacy = new Map(Array.from(scripts.kiro.matchAll(/\['([\w-]+)'\]\s*=\s*'([^']+)'/g), m => [m[1], m[2]]));
  assert.equal(legacy.size, 8);
  const social = "prod.us-east-1.auth.desktop.kiro.dev";
  assert.deepEqual(literalHosts("kiro"), [social]);
  assert.ok(rustHosts.includes(social));
  for (const [region, host] of legacy) {
    const arm = rustHosts.split("\n").find(line => line.includes('"' + region + '"') && line.includes("hosts.push("));
    assert.ok(arm?.replace("{region}", region).includes('"' + host + '"'), region);
  }
  assert.ok(rustHosts.includes("management.{region}.kiro.dev") && rustHosts.includes("oidc.{r}.amazonaws.com"));
  assert.match(scripts.kiro, /https:\/\/management\."\.\.region\.\."\.kiro\.dev/);
  assert.match(scripts.kiro, /https:\/\/oidc\."\.\.c\.idc_region\.\."\.amazonaws\.com/);
  assert.deepEqual(defaultHosts("kiro"), []);
  for (const region of new Set([...regions, ...legacy.keys()])) {
    const c = { runtime_region: region, profile_arn: "arn:aws:codewhisperer:" + region + ":123:profile/p" };
    const expected = regions.includes(region) ? ["management." + region + ".kiro.dev"] : [];
    if (legacy.has(region)) expected.push(legacy.get(region)!);
    assert.deepEqual(credentialHosts("kiro", { ...c, auth_method: "social" }, []), [...expected, social]);
    for (const idc_region of regions) {
      const hosts = credentialHosts("kiro", { ...c, auth_method: "idc", idc_region }, []);
      assert.deepEqual(hosts, [...expected, "oidc." + idc_region + ".amazonaws.com"]);
      assert.ok(hosts.length <= 8);
    }
  }
});

test("all providers have side and stack defaults with matching metric bindings", () => {
  const spec = JSON.parse(read("shared/render/device-card-defaults.json")).providers;
  sameMembers(Object.keys(spec), [...providers, "fallback"], "shared layout definitions");
  sameMembers(Object.keys(deviceProviderLayouts), Object.keys(spec), "generated desktop layouts");
  const metrics = (layout: ReturnType<typeof resolveDraftLayouts>["side"]) =>
    [...new Set(layout.widgets.flatMap(w => w.metric_tag ? [w.metric_tag] : []))];
  for (const p of providers) {
    const actual = resolveDraftLayouts(p, {});
    const generated = deviceCardLayouts[deviceProviderLayouts[p]];
    for (const mode of ["side", "stack"] as const) {
      sameMembers(metrics(generated[mode]), spec[p].metrics, p + " generated " + mode);
      // Codex and Antigravity upgrade the shared legacy defaults at runtime.
      const tags = metrics(actual[mode]);
      assert.ok(tags.length, p + " " + mode);
      if (p !== "codex" && p !== "antigravity") sameMembers(tags, spec[p].metrics, p + " " + mode);
    }
    sameMembers(metrics(actual.side), metrics(actual.stack), p + " runtime side and stack");
  }
});
