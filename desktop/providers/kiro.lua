local function enc(s) local t={};for i=1,#s do local b=string.byte(s,i);if (b>=48 and b<=57) or (b>=65 and b<=90) or (b>=97 and b<=122) or b==45 or b==46 or b==95 or b==126 then t[#t+1]=string.char(b) else t[#t+1]=string.format("%%%02X",b) end end;return table.concat(t) end
local function split(s,delimiter) local out={};local start=1;for i=1,#s do if string.sub(s,i,i)==delimiter then out[#out+1]=string.sub(s,start,i-1);start=i+1 end end;out[#out+1]=string.sub(s,start);return out end
return function(ctx)
  local c=ctx.credentials
  local routes={['us-east-1']='q.us-east-1.amazonaws.com',['eu-central-1']='q.eu-central-1.amazonaws.com',['us-gov-east-1']='q-fips.us-gov-east-1.amazonaws.com',['us-gov-west-1']='q-fips.us-gov-west-1.amazonaws.com',['us-iso-east-1']='q.us-iso-east-1.c2s.ic.gov',['us-isob-east-1']='q.us-isob-east-1.sc2s.sgov.gov',['us-isof-south-1']='q.us-isof-south-1.csp.hci.ic.gov',['us-isof-east-1']='q.us-isof-east-1.csp.hci.ic.gov'}
  if type(c.profile_arn)~="string" or c.profile_arn=="" then ctx.fail("PROFILE_REQUIRED") end
  local arn=split(c.profile_arn,":");local arnregion=arn[1]=="arn" and arn[4] or nil
  local region=c.runtime_region or arnregion
  local regions={['us-east-1']=true,['us-east-2']=true,['us-west-1']=true,['us-west-2']=true,['eu-central-1']=true,['eu-west-1']=true,['eu-west-2']=true,['eu-west-3']=true,['eu-north-1']=true,['ap-southeast-1']=true,['ap-southeast-2']=true,['ap-northeast-1']=true,['ap-northeast-2']=true,['ap-south-1']=true,['ca-central-1']=true,['sa-east-1']=true}
  if (not regions[region] and not routes[region]) or (arnregion and arnregion~=region) then ctx.fail("REGION_MISMATCH") end
  if c.auth_method~="social" and c.auth_method~="idc" then ctx.fail("AUTH_METHOD_MISMATCH") end
  local renewed=false
  local function renew()
    if renewed then ctx.fail("AUTH_REQUIRED") end
    renewed=true
    if c.refresh_owner=="device" then ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED") end
    if not c.refresh_token then ctx.fail("AUTH_REQUIRED") end
    local url="https://prod.us-east-1.auth.desktop.kiro.dev/refreshToken"
    local h={["Content-Type"]="application/json"};local body={refreshToken=c.refresh_token}
    if c.auth_method=="idc" then
      if not c.client_id or not c.client_secret or not regions[c.idc_region] then ctx.fail("AUTH_BINDING_REQUIRED") end
      if c.registration_expires_at and (not tonumber(c.registration_expires_at) or tonumber(c.registration_expires_at)<=ctx.now) then ctx.fail("AUTH_RELOGIN_REQUIRED") end
      url="https://oidc."..c.idc_region..".amazonaws.com/token"
      body={grantType="refresh_token",refreshToken=c.refresh_token,clientId=c.client_id,clientSecret=c.client_secret}
    end
    local r=ctx.request("POST",url,h,body)
    if r.status==429 then ctx.fail("AUTH_REFRESH_RATE_LIMITED") end
    if r.status>=500 then ctx.fail("HTTP_STATUS") end
    if r.status~=200 and type(r.body)=="table" and r.body.error=="invalid_client" then ctx.fail("AUTH_RELOGIN_REQUIRED") end
    if r.status~=200 or type(r.body)~="table" then ctx.fail("AUTH_REQUIRED") end
    local b=r.body.data or r.body;local at=b.accessToken or b.access_token
    if type(at)~="string" or at=="" then ctx.fail("AUTH_REQUIRED") end
    local n={};for k,v in pairs(c) do n[k]=v end
    n.access_token=at
    local rt=b.refreshToken or b.refresh_token
    if type(rt)=="string" and rt~="" then n.refresh_token=rt end
    local ttl=tonumber(b.expiresIn or b.expires_in);n.expires_at=ttl and ctx.now+ttl or nil
    ctx.commit_credentials(n);c=n
  end
  if not c.access_token or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then renew() end
  local query="?origin=AI_EDITOR&profileArn="..enc(c.profile_arn)
  local legacy=not regions[region]
  local function get()
    local h={Authorization="Bearer "..c.access_token,Accept="application/json"}
    if not legacy then
      if c.auth_method=="idc" then h.TokenType="SSO_OIDC" end
      local r=ctx.request("GET","https://management."..region..".kiro.dev/Get-Usage-Limits"..query.."&isEmailRequired=true",h)
      if not routes[region] or (r.status~=404 and r.status~=405) then return r end
      legacy=true;h.TokenType=nil
    end
    return ctx.request("GET","https://"..routes[region].."/getUsageLimits"..query.."&resourceType=AGENTIC_REQUEST&isEmailRequired=true",h)
  end
  local r=get();if r.status==401 then renew();r=get() end
  if r.status==401 then ctx.fail("AUTH_REQUIRED") end
  if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status~=200 then ctx.fail("HTTP_STATUS") end
  if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local b=r.body.usageState or r.body["kiro.resourceNotifications.usageState"] or r.body;local metrics={};local partial=false;local identities={}
  local function bucket(q,tag,label,reset)
    local total=tonumber(q.usageLimitWithPrecision or q.usageLimit or q.limit or q.total or q.totalCredits)
    local used=tonumber(q.currentUsageWithPrecision or q.currentUsage or q.used or q.usedCredits)
    if total and used then local left=math.max(0,total-used);metrics[#metrics+1]={tag=tag,label=label,value=left,unit=q.unit or "credits",remaining_percent=total>0 and math.min(100,left/total*100) or nil,reset_at=reset,pool=tag}
    elseif used then metrics[#metrics+1]={tag=tag..".used",label=label.." used",value=used,unit=q.unit or "credits",pool=tag}
    elseif total then metrics[#metrics+1]={tag=tag..".limit",label=label.." limit",value=total,unit=q.unit or "credits",pool=tag} end
  end
  for i,q in ipairs(b.usageBreakdownList or b.usageBreakdowns or {}) do
    if i>12 then partial=true;break end
    local identity=q.resourceId or q.id or q.resourceType;local id=identity or i
    if identity~=nil and type(id)=="number" then id=string.format("%.17g",id) end
    local safe={};for j=1,#tostring(id) do local byte=string.byte(tostring(id),j);safe[#safe+1]=string.format("%02x",byte) end
    local tag=identity==nil and "usage."..i or "usage.id."..table.concat(safe)
    if #tag>48 then local h=0;for j=1,#tostring(id) do h=(h*131+string.byte(tostring(id),j))%4294967296 end;tag="usage.hash."..string.format("%08x",math.floor(h)) end
    identities[tag]=(identities[tag] or 0)+1;if identities[tag]>1 then tag=tag.."."..identities[tag] end
    bucket(q,tag,q.displayName or q.resourceType or tag,q.resetAt or q.resetDate or b.nextDateReset)
    local trial=q.freeTrialInfo or q.freeTrialUsage
    if type(trial)=="table" then
      bucket(trial,tag..".trial","Free trial "..i,nil)
      local expiry=trial.expiryDate or trial.freeTrialExpiry
      if type(expiry)=="number" or (type(expiry)=="string" and #expiry<=48) then metrics[#metrics+1]={tag=tag..".trial.expires",label="Free trial expiry",value=expiry,unit="",pool=tag..".trial",status="expires"} end
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  while #metrics>32 do table.remove(metrics);partial=true end
  local plan=type(b.subscriptionInfo)=="table" and (b.subscriptionInfo.subscriptionName or b.subscriptionInfo.subscriptionTitle) or nil
  return {metrics=metrics,status=partial and "partial" or nil,subscription=plan and {plan=plan} or nil}
end
