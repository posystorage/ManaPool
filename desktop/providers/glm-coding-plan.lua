return function(ctx)
  local c=ctx.credentials
  if type(c.api_key)~="string" or c.api_key=="" then ctx.fail("AUTH_REQUIRED") end
  local base=c.base_url or "https://open.bigmodel.cn"
  if base~="https://open.bigmodel.cn" and base~="https://api.z.ai" then ctx.fail("AUTH_METHOD_MISMATCH") end
  local r=ctx.request("GET",base.."/api/monitor/usage/quota/limit",{Authorization=c.api_key,["Accept-Language"]="en-US,en",["Content-Type"]="application/json"})
  if r.status==401 then ctx.fail("AUTH_REQUIRED") end
  if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status~=200 then ctx.fail("HTTP_STATUS") end
  local body=r.body
  if type(body)~="table" or body.success==false or type(body.data)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local data=body.data
  if data.limits~=nil and type(data.limits)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local metrics={};local seen={};local partial=false
  for _,item in ipairs(data.limits or {}) do
    if type(item)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local tag,label,seconds
    local unit,number=tonumber(item.unit),tonumber(item.number)
    local prefix=item.type=="TOKENS_LIMIT" and "tokens" or item.type=="CREDIT_LIMIT" and "credits" or nil
    if prefix and unit==3 and number==5 then tag=prefix..".5h";label="5小时额度";seconds=18000
    elseif prefix and unit==6 and (number==1 or number==7) then tag=prefix..".week";label="每周额度";seconds=604800
    elseif item.type=="TOKENS_LIMIT" and item.unit==nil and item.number==nil then tag="tokens.unspecified";label="模型额度"
    elseif item.type=="TIME_LIMIT" then tag="mcp";label="MCP额度" end
    if tag then
      local used=tonumber(item.percentage)
      if not used or used~=used or used<0 or used>100 then ctx.fail("RESPONSE_SCHEMA") end
      if seen[tag] then partial=true
      else
        seen[tag]=true
        local reset
        if item.nextResetTime~=nil then
          local millis=tonumber(item.nextResetTime)
          if not millis or millis~=millis or millis<=0 or millis==math.huge then ctx.fail("RESPONSE_SCHEMA") end
          reset=math.floor(millis/1000)
        end
        local remaining=100-used
        metrics[#metrics+1]={tag=tag,label=label,value=remaining,unit="%",remaining_percent=remaining,reset_at=reset,pool=tag,period_seconds=seconds}
      end
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  local result={metrics=metrics,status=partial and "partial" or nil}
  if type(data.level)=="string" and #data.level>0 and #data.level<=96 then result.subscription={plan=data.level} end
  return result
end
