local TOKEN_URL="https://platform.claude.com/v1/oauth/token"
local TOKEN_FORM=false
-- Self-contained bounded Lua adapter. Never logs authentication material.
local function encode(s)
  local t={}
  for i=1,#s do local b=string.byte(s,i)
    if (b>=48 and b<=57) or (b>=65 and b<=90) or (b>=97 and b<=122) or b==45 or b==46 or b==95 or b==126 then t[#t+1]=string.char(b)
    else t[#t+1]=string.format("%%%02X",b) end
  end
  return table.concat(t)
end
return function(ctx)
  local c=ctx.credentials
  local function renew()
    if c.refresh_owner=="device" then ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED") end
    if not c.refresh_token or not c.client_id then ctx.fail("AUTH_REQUIRED") end
    local fields={grant_type="refresh_token",refresh_token=c.refresh_token,client_id=c.client_id}
    if c.client_secret then fields.client_secret=c.client_secret end
    local body=fields
    local headers={["Content-Type"]="application/json"}
    if TOKEN_FORM then
      local t={}
      for k,v in pairs(fields) do t[#t+1]=encode(k).."="..encode(v) end
      body=table.concat(t,"&");headers["Content-Type"]="application/x-www-form-urlencoded"
    end
    local r=ctx.request("POST",TOKEN_URL,headers,body)
    if r.status~=200 or type(r.body)~="table" or type(r.body.access_token)~="string" then ctx.fail("AUTH_REQUIRED") end
    local next={}
    for k,v in pairs(c) do next[k]=v end
    next.access_token=r.body.access_token
    if r.body.refresh_token then next.refresh_token=r.body.refresh_token end
    next.expires_at=ctx.now+(tonumber(r.body.expires_in) or 3600)
    ctx.commit_credentials(next) -- Durably commit before issuing the quota request.
    c=next
  end
  local function request(method,url,headers,body)
    local expiry=tonumber(c.expires_at)
    if not c.access_token or c.access_token=="" or (expiry and expiry<=ctx.now) then renew()
    elseif expiry and expiry<=ctx.now+60 and c.refresh_token and c.client_id and c.refresh_owner~="device" then renew() end
    headers=headers or {};headers.Authorization="Bearer "..c.access_token
    local r=ctx.request(method,url,headers,body)
    if r.status==401 then renew();headers.Authorization="Bearer "..c.access_token;r=ctx.request(method,url,headers,body) end
    if r.status==401 then ctx.fail("AUTH_REQUIRED") end
    if r.status==429 then ctx.fail("RATE_LIMIT") end
    if r.status<200 or r.status>=300 then ctx.fail("HTTP_STATUS") end
    if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    return r.body
  end
  local r=request("GET","https://api.anthropic.com/api/oauth/usage",{["anthropic-beta"]="oauth-2025-04-20"})
  local metrics={}
  for key,w in pairs(r) do
    if type(key)=="string" and type(w)=="table" and (w.utilization~=nil or w.resets_at~=nil) then
      local left
      if w.utilization~=nil then
        if type(w.utilization)~="number" then ctx.fail("RESPONSE_SCHEMA") end
        left=100-w.utilization
      end
      metrics[#metrics+1]={tag=key,label=key,value=left,unit="%",remaining_percent=left,reset_at=w.resets_at,pool=key,window=key,period_seconds=key=="five_hour" and 18000 or string.sub(key,1,9)=="seven_day" and 604800 or nil,status=left and "ok" or "unavailable"}
    end
  end
  if type(r.extra_usage)=="table" then
    for _,key in ipairs({"used_credits","monthly_limit"}) do
      if r.extra_usage[key]~=nil then
        local amount=tonumber(r.extra_usage[key])
        if not amount or amount<0 then ctx.fail("RESPONSE_SCHEMA") end
        metrics[#metrics+1]={tag="extra_usage."..key,label="Extra usage "..key,value=amount,unit="credits",pool="extra_usage",window="month"}
      end
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  table.sort(metrics,function(a,b) return a.tag<b.tag end)
  return {metrics=metrics}
end

