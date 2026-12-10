import test from "node:test";
import assert from "node:assert/strict";
import {recommendedLayout,validateLayout,preferredMetric} from "../src/model.ts";
test("Codex monthly windows bind without fabricating weekly windows",()=>{
  const metrics=[{tag:"general.primary_window",pool:"general",window:"2592000s",period_seconds:2592000,value:45,unit:"%",remaining_percent:45}];
  for(const wide of [false,true]){
    const layout=recommendedLayout("codex",metrics,wide);validateLayout(layout);
    assert(layout.widgets.some(w=>w.binding==="value_unit"&&w.metric_tag===metrics[0].tag));
    assert(layout.widgets.some(w=>w.text==="30天"));
    const calendar=recommendedLayout("codex",[{...metrics[0],window:"month"}],wide);
    assert(calendar.widgets.some(w=>w.text==="本月"));
    assert(!layout.widgets.some(w=>w.text==="本周"||w.text==="5小时"));
  }
  assert.equal(preferredMetric([{...metrics[0],period_seconds:86400,window:"day"}],"codex")?.period_seconds,86400);
});
test("API key balances on Codex and Claude preserve currency without quota bars",()=>{
  for(const provider of ["codex","claude","newapi","sub2api"] as const){
    const metrics=[{tag:"balance.CNY.total_balance",label:"可用余额",value:0,unit:"CNY"}];
    const layout=recommendedLayout(provider,metrics);validateLayout(layout);
    assert.equal(preferredMetric(metrics,provider)?.value,0);
    assert(layout.widgets.some(w=>w.metric_tag===metrics[0].tag));
    assert(!layout.widgets.some(w=>w.type==="bar"));
  }
});
test("Antigravity monthly buckets stay independent of credits",()=>{
  const metrics=[{tag:"quota.3p-monthly",pool:"3p-monthly",window:"month",period_seconds:2592000,value:70,unit:"%",remaining_percent:70},{tag:"credit.monthly",value:100,unit:"credits"}];
  for(const wide of [false,true]){
    const layout=recommendedLayout("antigravity",metrics,wide);validateLayout(layout);
    assert(layout.widgets.some(w=>w.metric_tag==="quota.3p-monthly"));
    assert(!layout.widgets.some(w=>w.metric_tag==="credit.monthly"));
  }
});
