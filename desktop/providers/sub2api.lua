return function(ctx)
  local c=ctx.credentials
  local base=c.base_url or ""
  while string.sub(base,-1)=="/" do base=string.sub(base,1,-2) end
  if base=="" then ctx.fail("BASE_URL_REQUIRED") end
  local h={Authorization="Bearer "..(c.api_key or ""),Accept="application/json"}
  local r=ctx.request("GET",base.."/usage",h)
  if r.status==404 then
    local alternative=string.sub(base,-3)=="/v1" and string.sub(base,1,-4) or base.."/v1"
    r=ctx.request("GET",alternative.."/usage",h)
  end
  if r.status==401 then ctx.fail("AUTH_REQUIRED") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status<200 or r.status>=300 then ctx.fail("HTTP_STATUS") end
  if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local b=type(r.body.data)=="table" and r.body.data or r.body
  local q=type(b.quota)=="table" and b.quota or {}
  local unit=type(b.unit)=="string" and b.unit or type(q.unit)=="string" and q.unit or ""
  local function number(v)
    local n=tonumber(v)
    if n and n==n and n~=math.huge and n~=-math.huge and n>=0 then return n end
  end
  local balance=number(b.balance)
  local left=number(b.remaining) or number(q.remaining)
  local total=q.unlimited~=true and number(q.limit) or nil
  local used=number(q.used)
  if not left and total and used then left=math.max(0,total-used) end
  local metrics={}
  local tagunit=(unit=="CNY" or unit=="USD" or unit=="EUR") and unit or "amount"
  for _,field in ipairs({{"total_balance",balance or left,"可用余额"},{"quota_remaining",left,"密钥剩余额度"},{"limit",total,"密钥总额度"},{"used",used,"已用额度"}}) do
    if field[2]~=nil then metrics[#metrics+1]={tag="balance."..tagunit.."."..field[1],label=field[3],value=field[2],unit=unit,pool="balance"} end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  return {metrics=metrics,subscription=type(b.planName)=="string" and {plan=b.planName} or nil}
end
