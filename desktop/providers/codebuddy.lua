return function(ctx)
  local c=ctx.credentials
  local hosts={codebuddy="www.codebuddy.ai",["codebuddy-cn"]="www.codebuddy.cn",workbuddy="copilot.tencent.com"}
  if not hosts[c.provider] then ctx.fail("PROVIDER_MISMATCH") end
  local base="https://"..hosts[c.provider]
  local ua="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/147.0.0.0 Safari/537.36"
  local function renew()
    if c.refresh_owner=="device" then ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED") end
    if not c.refresh_token or not c.access_token then ctx.fail("AUTH_REQUIRED") end
    local h={Authorization="Bearer "..c.access_token,["X-Refresh-Token"]=c.refresh_token,["X-Auth-Refresh-Source"]=c.provider=="codebuddy" and "ide-main" or "plugin",["Content-Type"]="application/json",Accept="application/json"}
    h["User-Agent"]=ua
    if c.domain then h["X-Domain"]=c.domain end
    local r=ctx.request("POST",base.."/v2/plugin/auth/token/refresh",h,{})
    if r.status~=200 or type(r.body)~="table" then ctx.fail("AUTH_REQUIRED") end
    if r.body.code and tonumber(r.body.code)~=0 and tonumber(r.body.code)~=200 then ctx.fail("AUTH_REQUIRED") end
    local b=r.body.data or r.body;local at=b.accessToken or b.access_token
    if type(at)~="string" or at=="" then ctx.fail("AUTH_REQUIRED") end
    local n={};for k,v in pairs(c) do n[k]=v end
    n.access_token=at;n.refresh_token=b.refreshToken or b.refresh_token or c.refresh_token
    local expiry=tonumber(b.expiresAt or b.expires_at);if expiry and expiry>100000000000 then expiry=expiry/1000 end
    local ttl=tonumber(b.expiresIn or b.expires_in);n.expires_at=expiry or (ttl and ctx.now+ttl or nil)
    ctx.commit_credentials(n);c=n
  end
  if not c.access_token or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then renew() end
  local enterprise=type(c.enterprise_id)=="string" and c.enterprise_id~=""
  local path=enterprise and "/v2/billing/meter/get-enterprise-user-usage" or "/v2/billing/meter/get-user-resource"
  local body={}
  if not enterprise then
    body={PageNumber=1,PageSize=100,ProductCode="p_tcaca",Status={0,3}}
    if c.provider=="workbuddy" then body.OnlyValidPeriod=true
    else
      -- Explicit range supplied by the desktop normalizer; Lua has no local-time formatter.
      if not c.package_end_time_begin or not c.package_end_time_end then ctx.fail("QUERY_RANGE_REQUIRED") end
      body.PackageEndTimeRangeBegin=c.package_end_time_begin;body.PackageEndTimeRangeEnd=c.package_end_time_end
    end
  end
  local function get()
    local h={Authorization="Bearer "..c.access_token,Accept="application/json, text/plain, */*",["Content-Type"]="application/json"}
    h["User-Agent"]=ua
    if c.uid then h["X-User-Id"]=c.uid end
    if c.provider=="workbuddy" and c.domain then h["X-Domain"]=c.domain end
    if enterprise then h["X-Enterprise-Id"]=c.enterprise_id;h["X-Tenant-Id"]=c.tenant_id or c.enterprise_id;if c.domain then h["X-Domain"]=c.domain end end
    return ctx.request("POST",base..path,h,body)
  end
  local r=get();if r.status==401 then renew();r=get() end
  if r.status==401 then ctx.fail("AUTH_REQUIRED") end
  if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status~=200 then ctx.fail("HTTP_STATUS") end
  if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local b=r.body;if b.code and tonumber(b.code)~=0 and tonumber(b.code)~=200 then ctx.fail("RESPONSE_SCHEMA") end
  local data=b.data or b;if type(data.data)=="table" then data=data.data end
  local resources=data.resources or (data.Response and data.Response.Data and data.Response.Data.Accounts)
  if enterprise then resources={{PackageName="Enterprise",CycleCapacitySizePrecise=data.limit_num or data.limitNum,CycleCapacityUsedPrecise=data.used_num or data.usedNum or data.credit,CycleResetTime=data.cycle_reset_time or data.cycleResetTime}} end
  local metrics={};local partial=false;local identities={}
  for i,q in ipairs(type(resources)=="table" and resources or {}) do
    if i>24 then partial=true;break end
    local total=tonumber(q.CycleCapacitySizePrecise or q.CycleCapacitySize)
    local used=tonumber(q.CycleCapacityUsedPrecise or q.CycleCapacityUsed)
    local left=tonumber(q.CycleCapacityRemainPrecise or q.CycleCapacityRemain)
    local cycle=total or used or left
    -- Non-cycle capacity belongs to a different scope: never mix the two.
    if not total and not used and not left then
      total=tonumber(q.CapacitySizePrecise or q.CapacitySize)
      used=tonumber(q.CapacityUsedPrecise or q.CapacityUsed)
      left=tonumber(q.CapacityRemainPrecise or q.CapacityRemain)
    end
    if not left and total and used and total>=0 then left=math.max(0,total-used) end
    local identity=q.ResourceId or q.AccountId or q.PackageCode or q.PackageName
    local id=identity or i;local tag="resource."..i
    if identity~=nil and type(id)=="number" then id=string.format("%.17g",id) end
    if identity~=nil then local t={};for j=1,#tostring(id) do t[#t+1]=string.format("%02x",string.byte(tostring(id),j)) end;tag="resource.id."..table.concat(t) end
    if #tag>48 then local h=0;for j=1,#tostring(id) do h=(h*131+string.byte(tostring(id),j))%4294967296 end;tag="resource.hash."..string.format("%08x",math.floor(h)) end
    identities[tag]=(identities[tag] or 0)+1;if identities[tag]>1 then tag=tag.."."..identities[tag] end
    local label=q.PackageName or q.ResourceName or tag
    local unit=q.CapacityUnit or q.Unit or "credits"
    if total==-1 then metrics[#metrics+1]={tag=tag,label=label,value="Unlimited",unit="",status="unlimited",pool=tag}
    elseif left then metrics[#metrics+1]={tag=tag,label=label,value=left,unit=unit,remaining_percent=total and total>0 and math.max(0,math.min(100,left/total*100)) or nil,reset_at=cycle and q.CycleResetTime or nil,pool=tag}
    elseif used then metrics[#metrics+1]={tag=tag..".used",label=label.." used",value=used,unit=unit,pool=tag} end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  return {metrics=metrics,status=partial and "partial" or nil}
end
