return function(ctx)
  local c=ctx.credentials
  local hosts={codebuddy="www.codebuddy.ai",["codebuddy-cn"]="www.codebuddy.cn",workbuddy="copilot.tencent.com"}
  if not hosts[c.provider] then ctx.fail("PROVIDER_MISMATCH") end
  local base="https://"..hosts[c.provider]
  local work=c.provider=="workbuddy"
  local org=c.enterprise_id
  local function headers()
    return {Authorization="Bearer "..c.access_token,Accept="application/json",["Content-Type"]="application/json",["User-Agent"]="Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/147.0.0.0 Safari/537.36"}
  end
  local renewed=false
  local function renew()
    if c.refresh_owner=="device" then ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED") end
    if renewed or not c.refresh_token or not c.access_token then ctx.fail("AUTH_REQUIRED") end
    renewed=true
    local h=headers()
    h["X-Refresh-Token"]=c.refresh_token
    h["X-Auth-Refresh-Source"]=work and "plugin" or "ide-main"
    h["X-Domain"]=c.domain or (work and hosts.workbuddy or nil)
    local r=ctx.request("POST",base.."/v2/plugin/auth/token/refresh",h,work and {} or nil)
    if r.status==429 then ctx.fail("AUTH_REFRESH_RATE_LIMITED") end
    if r.status>=500 then ctx.fail("HTTP_STATUS") end
    if r.status~=200 or type(r.body)~="table" then ctx.fail("AUTH_REQUIRED") end
    if r.body.code and tonumber(r.body.code)~=0 and tonumber(r.body.code)~=200 then ctx.fail("AUTH_REQUIRED") end
    local b=r.body.data or r.body;local at=b.accessToken or b.access_token
    if type(at)~="string" or at=="" then ctx.fail("AUTH_REQUIRED") end
    local n={};for k,v in pairs(c) do n[k]=v end
    n.access_token=at
    local rt=b.refreshToken or b.refresh_token
    if type(rt)=="string" and rt~="" then n.refresh_token=rt end
    local expiry=tonumber(b.expiresAt or b.expires_at);if expiry and expiry>100000000000 then expiry=expiry//1000 end
    local ttl=tonumber(b.expiresIn or b.expires_in);n.expires_at=expiry or (ttl and ctx.now+ttl or nil)
    ctx.commit_credentials(n);c=n
  end
  if not c.access_token or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then renew() end
  local function post(path,body)
    local h=headers()
    h["X-User-Id"]=c.uid
    if work or org then h["X-Domain"]=c.domain end
    if org then h["X-Enterprise-Id"]=org;h["X-Tenant-Id"]=c.tenant_id or org end
    local r=ctx.request("POST",base..path,h,body)
    if r.status==401 then renew();return post(path,body) end
    if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
    if r.status==429 then ctx.fail("RATE_LIMIT") end
    if r.status~=200 then ctx.fail("HTTP_STATUS") end
    local b=r.body
    if type(b)~="table" or (b.code and tonumber(b.code)~=0 and tonumber(b.code)~=200) then ctx.fail("RESPONSE_SCHEMA") end
    local d=b.data or b
    return d.data or d
  end
  local function date(t)
    local z=t//86400+719468
    local e=z//146097;local d=z%146097
    local y=(d-d//1460+d//36524-d//146096)//365
    d=d-(365*y+y//4-y//100)
    local m=(5*d+2)//153
    d=d-(153*m+2)//5+1
    return string.format("%04d-%02d-%02d %02d:%02d:%02d",y+e*400+(m>=10 and 1 or 0),(m+2)%12+1,d,t//3600%24,t//60%60,t%60)
  end
  local now=ctx.now+(c.utc_offset_minutes or 480)*60
  local resources,seen={},{}
  local partial=false
  local function pages(path,body)
    local count,total=0
    for i=1,2 do
      body.PageNumber=i
      local d=post(path,body)
      d=d.Response and d.Response.Data or d
      local rows=d.Accounts or d.resources or {}
      if type(rows)~="table" then ctx.fail("RESPONSE_SCHEMA") end
      for _,q in ipairs(rows) do
        local id=q.ResourceId
        if type(id)=="number" then id=string.format("%.17g",id) end
        if not id or id=="" or not seen[id] then
          if id then seen[id]=true end
          resources[#resources+1]=q
          if #resources>24 then partial=true;return end
        end
      end
      count=count+#rows;total=tonumber(d.TotalCount) or total
      if total and total>0 then
        if count>=total then return end
      elseif #rows<body.PageSize then return end
    end
    partial=true
  end
  if org then
    local d=post("/v2/billing/meter/get-enterprise-user-usage",{})
    resources={{PackageName="Enterprise",CycleCapacitySizePrecise=d.limit_num or d.limitNum,CycleCapacityUsedPrecise=d.used_num or d.usedNum or d.credit,CycleResetTime=d.cycle_reset_time or d.cycleResetTime}}
  elseif work then
    local path="/billing/meter/get-user-resource-"
    local summary=post(path.."summary",{})
    if summary.Packages and type(summary.Packages)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local day=string.sub(date(now),1,10)
    pages(path.."paid-packages",{PageSize=200,Status={0,3},NeedRenewInfo=true,PackageCodes={"TCACA_code_002_AkiJS3ZHF5","TCACA_code_005_maRGyrHhw1","TCACA_code_003_FAnt7lcmRT","TCACA_code_023_4xbGhMrE6q","TCACA_code_026_BaESVICNoi","TCACA_code_027_0FCGVA6vSa","TCACA_code_043_6oIkxT7Z0S","TCACA_code_009_0XmEQc2xOf","TCACA_code_038_OhvqZtiPKr","TCACA_code_036_lupO5WgNdG"}})
    pages(path.."free-packages",{PageSize=200,Status={0,3},SlicePeriodStartTime=day.." 00:00:00",SlicePeriodEndTime=day.." 23:59:59",PackageCodes={"TCACA_code_001_PqouKr6QWV","TCACA_code_008_cfWoLwvjU4","TCACA_code_035_ArVxJcGDsm","TCACA_code_006_DbXS0lrypC","TCACA_code_039_KRcQj7wUat","TCACA_code_040_mi9rCYg46x","TCACA_code_007_nzdH5h4Nl0","TCACA_code_028_NtpWi0jzXs","TCACA_code_037_WxOD3MpI2o","TCACA_code_029_6wCGEWquYy","TCACA_code_030_BjSt89qTvr"}})
    if #resources==0 and summary.Packages then resources=summary.Packages;partial=true end
  else
    pages("/v2/billing/meter/get-user-resource",{PageSize=100,ProductCode="p_tcaca",Status={0,3},PackageEndTimeRangeBegin=date(now),PackageEndTimeRangeEnd=date(now+365*101*86400)})
  end
  local metrics,identities={},{}
  for i,q in ipairs(resources) do
    if i>24 then partial=true;break end
    if type(q)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local total=tonumber(q.CycleCapacitySizePrecise or q.CycleCapacitySize)
    local used=tonumber(q.CycleCapacityUsedPrecise or q.CycleCapacityUsed)
    local left=tonumber(q.CycleCapacityRemainPrecise or q.CycleCapacityRemain)
    local cycle=total or used or left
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
