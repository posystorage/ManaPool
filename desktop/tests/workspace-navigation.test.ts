import assert from "node:assert/strict";
import test from "node:test";
import { workspaceHistory } from "../src/workspace-navigation.ts";

test("back restores the original account, tab and device section without duplicate entries", () => {
  const history = workspaceHistory();
  history.visit({ page: "account", account: "first", tab: "design" });
  history.visit({ page: "account", account: "first", tab: "settings" });
  history.visit({ page: "devices", tab: "connection" });
  history.visit({ page: "devices", tab: "home" });
  history.visit({ page: "devices", tab: "connection" });
  history.back();
  assert.deepEqual(history.current, { page: "account", account: "first", tab: "settings" });
  history.back();
  assert.deepEqual(history.current, { page: "dashboard" });
  assert.equal(history.canGoBack, false);
});

test("deleted accounts are skipped when retracing navigation", () => {
  const history = workspaceHistory();
  history.visit({ page: "accounts" });
  history.visit({ page: "account", account: "removed", tab: "settings" });
  history.visit({ page: "logs" });
  history.reconcile(route => route.account !== "removed", { page: "accounts" });
  history.back();
  assert.deepEqual(history.current, { page: "accounts" });
});

test("removing the current account replaces it with its parent without a repeated back stop", () => {
  const history = workspaceHistory();
  history.visit({ page: "accounts" });
  history.visit({ page: "account", account: "removed", tab: "design" });
  history.reconcile(route => route.account !== "removed", { page: "accounts" });
  assert.deepEqual(history.current, { page: "accounts" });
  history.back();
  assert.deepEqual(history.current, { page: "dashboard" });
  assert.equal(history.canGoBack, false);
});

test("breadcrumb returns to the parent and drops its visited child routes", () => {
  const history = workspaceHistory();
  history.visit({ page: "accounts" });
  history.visit({ page: "account", account: "first", tab: "settings" });
  history.visit({ page: "account", account: "second", tab: "design" });
  history.up({ page: "accounts" });
  assert.deepEqual(history.current, { page: "accounts" });
  history.back();
  assert.deepEqual(history.current, { page: "dashboard" });
});
