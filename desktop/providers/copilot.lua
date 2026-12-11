-- GitHub root OAuth token is not the short-lived derived Copilot token.
return function(ctx)
  local c=ctx.credentials
  if c.auth_mode and c.auth_mode~="github_root" then ctx.fail("AUTH_METHOD_MISMATCH") end
  local token=c.github_access_token or c.access_token
  if not token or token=="" or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then ctx.fail("AUTH_REQUIRED") end
  local headers={Authorization="token "..token,Accept="application/json",["X-GitHub-Api-Version"]="2025-04-01",["User-Agent"]="antigravity-cockpit-tools"}
  local function get(url,optional)
    local request=optional and ctx.optional_request or ctx.request
    local r=request("GET",url,headers)
    if optional and not r then return nil end
    if optional and (r.status~=200 or type(r.body)~="table") then return nil end
    if r.status==401 then ctx.fail("AUTH_REQUIRED") end
    if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
    if r.status==429 then ctx.fail("RATE_LIMIT") end
    if r.status~=200 then ctx.fail("HTTP_STATUS") end
    if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    return r.body
  end
  local derived=get("https://api.github.com/copilot_internal/v2/token")
  local user=get("https://api.github.com/copilot_internal/user",type(derived.limited_user_quotas)=="table")
  local partial=not user;user=user or {}
  local metrics={};local seen={}
  local totals={}
  if type(derived.token)=="string" then
    local start=1
    for i=1,#derived.token+1 do
      if i>#derived.token or string.sub(derived.token,i,i)==";" then
        local field=string.sub(derived.token,start,i-1)
        for j=1,#field do if string.sub(field,j,j)=="=" then totals[string.sub(field,1,j-1)]=tonumber(string.sub(field,j+1));break end end
        start=i+1
      end
    end
  end
  local snapshots=user.quota_snapshots
  if type(snapshots)=="table" then
    for _,key in ipairs({"chat","completions","premium_models","premium_interactions"}) do
      local q=snapshots[key]
      if type(q)=="table" then
        seen[key]=true
        local p=tonumber(q.percent_remaining)
        if p and (p<0 or p>100) then ctx.fail("RESPONSE_SCHEMA") end
        if q.unlimited==true then metrics[#metrics+1]={tag=key,label=key,value="Unlimited",unit="",status="unlimited",pool=key}
        elseif p then metrics[#metrics+1]={tag=key,label=key,value=p,unit="%",remaining_percent=p,reset_at=user.quota_reset_date,pool=key}
        else
          local remaining=tonumber(q.remaining)
          if remaining then metrics[#metrics+1]={tag=key,label=key,value=remaining,unit="requests",reset_at=user.quota_reset_date,pool=key} end
        end
      end
    end
  end
  if type(derived.limited_user_quotas)=="table" then
    for _,key in ipairs({"chat","completions"}) do
      local n=tonumber(derived.limited_user_quotas[key])
      local total=totals[key=="chat" and "tq" or "cq"]
      if n and not seen[key] then metrics[#metrics+1]={tag=key,label=key,value=n,unit="requests",remaining_percent=total and total>0 and math.max(0,math.min(100,n/total*100)) or nil,reset_at=derived.limited_user_reset_date,pool=key} end
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  local plan=user.copilot_plan or derived.sku
  return {metrics=metrics,status=partial and "partial" or nil,subscription=plan and {plan=plan} or nil}
end
