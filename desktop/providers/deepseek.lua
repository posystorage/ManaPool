return function(ctx)
  local base=ctx.credentials.base_url or "https://api.deepseek.com"
  while string.sub(base,-1)=="/" do base=string.sub(base,1,-2) end
  if string.sub(base,-3)=="/v1" then base=string.sub(base,1,-4) end
  local r=ctx.get(base.."/user/balance",{Authorization="Bearer "..ctx.credentials.api_key})
  local metrics={}
  local labels={total_balance="总余额",granted_balance="赠送余额",topped_up_balance="充值余额"}
  for _,b in ipairs(r.balance_infos or {}) do
    if type(b.currency)~="string" or #b.currency~=3 then ctx.fail("RESPONSE_SCHEMA") end
    for _,field in ipairs({"total_balance","granted_balance","topped_up_balance"}) do
      if b[field]~=nil then
        local balance=tonumber(b[field])
        if not balance or balance<0 then ctx.fail("BALANCE_INVALID") end
        metrics[#metrics+1]={tag="balance."..b.currency.."."..field,label=b.currency.." "..labels[field],value=balance,unit=b.currency,pool="balance"}
      end
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  table.sort(metrics,function(a,b) return a.tag<b.tag end)
  return {metrics=metrics}
end

