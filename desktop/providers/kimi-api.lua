return function(ctx)
  local r=ctx.get("https://api.moonshot.cn/v1/users/me/balance",{Authorization="Bearer "..ctx.credentials.api_key})
  if type(r)~="table" or r.code~=0 or r.status~=true or type(r.data)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local metrics={}
  local fields={{"available_balance","可用余额","total_balance"},{"voucher_balance","代金券余额","granted_balance"},{"cash_balance","现金余额","topped_up_balance"}}
  for _,item in ipairs(fields) do
    local value=r.data[item[1]]
    if value~=nil then
      if type(value)~="number" or (item[1]~="cash_balance" and value<0) then ctx.fail("RESPONSE_SCHEMA") end
      metrics[#metrics+1]={tag="balance.CNY."..item[3],label=item[2],value=value,unit="CNY",pool="balance"}
    end
  end
  if r.data.available_balance==nil then ctx.fail("QUOTA_MISSING") end
  return {metrics=metrics}
end
