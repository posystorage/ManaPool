-- Billing amounts are display currency; /billing/usage is in hundredths.
-- Raw token quota is deliberately never converted using a guessed multiplier.
return function(ctx)
  local c=ctx.credentials
  local base=c.base_url or ""
  while string.sub(base,-1)=="/" do base=string.sub(base,1,-2) end
  if base=="" then ctx.fail("BASE_URL_REQUIRED") end
  local headers={Authorization="Bearer "..(c.api_key or ""),Accept="application/json"}
  local function get(url,optional)
    local r=ctx.request("GET",url,headers)
    if optional and (r.status<200 or r.status>=300 or type(r.body)~="table") then return nil end
    if r.status==401 then ctx.fail("AUTH_REQUIRED") end
    if r.status==429 then ctx.fail("RATE_LIMIT") end
    if r.status<200 or r.status>=300 then ctx.fail("HTTP_STATUS") end
    if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    return type(r.body.data)=="table" and r.body.data or r.body
  end
  local subscription=get(base.."/dashboard/billing/subscription")
  local usage=get(base.."/dashboard/billing/usage")
  local api=string.sub(base,-3)=="/v1" and string.sub(base,1,-4) or base
  local token=get(api.."/api/usage/token/",true)
  local function amount(v)
    local n=tonumber(v)
    if n and n==n and n~=math.huge and n~=-math.huge and n>=0 then return n end
  end
  local total,used,left,unit
  local display=token and token.display
  if type(display)=="table" then
    total=amount(display.total);used=amount(display.used);left=amount(display.remaining)
    unit=type(display.unit)=="string" and display.unit or ""
    while #unit>0 and string.byte(unit,1)<=32 do unit=string.sub(unit,2) end
    while #unit>0 and string.byte(unit,-1)<=32 do unit=string.sub(unit,1,-2) end
  else
    total=amount(subscription.hard_limit_usd)
    if total and total>=100000000 then total=nil end
    used=amount(usage.total_usage)
    if used then used=used/100 end
    unit=type(subscription.unit)=="string" and subscription.unit or ""
  end
  if not left and total and used then left=math.max(0,total-used) end
  if not used and total and left and total>=left then used=total-left end
  -- An unlimited API key says nothing about the wallet balance.
  local metrics={}
  local tagunit=(unit=="CNY" or unit=="USD" or unit=="EUR") and unit or "amount"
  for _,field in ipairs({{"total_balance",left,"可用余额"},{"limit",total,"总额度"},{"used",used,"已用金额"}}) do
    if field[2]~=nil then metrics[#metrics+1]={tag="balance."..tagunit.."."..field[1],label=field[3],value=field[2],unit=unit,pool="balance"} end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  return {metrics=metrics}
end
