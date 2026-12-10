local U="https://oauth2.googleapis.com/token"
local function enc(s)
local t={}
for i=1,#s do local b=string.byte(s,i)
if(b>=48 and b<=57)or(b>=65 and b<=90)or(b>=97 and b<=122)or b==45 or b==46 or b==95 or b==126 then t[#t+1]=string.char(b)
else t[#t+1]=string.format("%%%02X",b)end
end
return table.concat(t)
end
local function object(t)return type(t)=="table" and t or{}end
return function(ctx)
if not ctx.features or not ctx.features.json_select then ctx.fail("RUNTIME_FEATURE_REQUIRED")end
local c=ctx.credentials
local function call(opt,...)return (opt and ctx.optional_request or ctx.request)(...)end
local function renew(opt)
if c.refresh_owner=="device" then if opt then return false end;ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED")end
if not c.refresh_token or not c.client_id then if opt then return false end;ctx.fail("AUTH_REQUIRED")end
local f={grant_type="refresh_token",refresh_token=c.refresh_token,client_id=c.client_id}
if c.client_secret then f.client_secret=c.client_secret end
local t={}
for k,v in pairs(f)do t[#t+1]=enc(k).."="..enc(v)end
local h={["Content-Type"]="application/x-www-form-urlencoded"}
local r,e=call(opt,"POST",U,h,table.concat(t,"&"))
if not r then return false,e end
if r.status~=200 or type(r.body)~="table" or type(r.body.access_token)~="string" or r.body.access_token=="" then
e=ctx.oauth_error and ctx.oauth_error(r)or"HTTP_STATUS"
if opt then return false,e end;ctx.fail(e)end
local n={}
for k,v in pairs(c)do n[k]=v end
n.access_token=r.body.access_token
if r.body.refresh_token then n.refresh_token=r.body.refresh_token end
n.expires_at=ctx.now+(tonumber(r.body.expires_in)or 3600)
ctx.commit_credentials(n)
c=n
return true
end
local function request(method,url,h,b,opt,options,recover)
local expiry=tonumber(c.expires_at)
if not c.access_token or c.access_token=="" or(expiry and expiry<=ctx.now)then renew()
elseif expiry and expiry<=ctx.now+60 and c.refresh_token and c.client_id and c.refresh_owner~="device" then renew()end
h=h or{};h.Authorization="Bearer "..c.access_token
local r,e=call(opt or recover,method,url,h,b,options)
if r and r.status==401 then
local ok,err=renew(opt)
if not ok then return nil,err or "AUTH_REQUIRED" end
h.Authorization="Bearer "..c.access_token;r,e=call(opt or recover,method,url,h,b,options)end
if not r then return nil,e end
local err,status=nil,r.status
if status==429 then err="RATE_LIMIT"
elseif status==401 then err="AUTH_REQUIRED"
elseif status==403 then
err="ACCOUNT_FORBIDDEN"
for _,d in ipairs(object(object(object(r.body).error).details))do
if type(d)=="table" and d.reason=="VALIDATION_REQUIRED" then err="VALIDATION_REQUIRED" end
if type(d)=="table" and d.reason=="SUBSCRIPTION_REQUIRED" then err="SUBSCRIPTION_REQUIRED" end
end
elseif status<200 or status>=300 then err="HTTP_STATUS"
elseif type(r.body)~="table" then err="RESPONSE_SCHEMA" end
if err then if opt then return nil,err else ctx.fail(err)end end
return r.body
end
local function pid(p)
if type(p)=="table" then p=p.id end
if type(p)~="string" then return nil end
local a,b=1,#p
while a<=b and string.byte(p,a)<=32 do a=a+1 end
while b>=a and string.byte(p,b)<=32 do b=b-1 end
p=string.sub(p,a,b)
if p=="" or p=="aicode-consumers" then return nil end
return p
end
local p=pid(c.project_id)
local ver="2.25.0"
local ua="antigravity/hub/"..ver.." (aidev_client; os_type=windows; arch=amd64)"
local base=c.is_gcp_tos==true and p and "https://cloudcode-pa.googleapis.com/" or "https://daily-cloudcode-pa.googleapis.com/"
local h={["Content-Type"]="application/json",["Accept-Encoding"]="identity"}
local meta={ideName="antigravity",ideType="ANTIGRAVITY",ideVersion=ver,pluginVersion="0.8.3",platform="WINDOWS_AMD64",updateChannel="stable",pluginType="GEMINI",duetProject=p}
h["x-goog-api-client"]="gl-node/22.21.1"
h["User-Agent"]=ua.." google-api-nodejs-client/10.3.0"
local d=request("POST",base.."v1internal:loadCodeAssist",h,{metadata=meta,mode="FULL_ELIGIBILITY_CHECK",cloudaicompanionProject=p})
h["x-goog-api-client"]=nil;h["User-Agent"]=ua
p=pid(d.cloudaicompanionProject)or p
local current=object(d.currentTier)
local tos=current.usesGcpTos
if type(tos)~="boolean" then
for _,tier in ipairs(object(d.allowedTiers))do if object(tier).isDefault==true then tos=tier.usesGcpTos;break end end
end
if c.refresh_owner~="device" and (p~=c.project_id or(type(tos)=="boolean" and tos~=c.is_gcp_tos))then
local n={};for k,v in pairs(c)do n[k]=v end
n.project_id=p
if type(tos)=="boolean" then n.is_gcp_tos=tos end
ctx.commit_credentials(n);c=n
end
local pl={project=p}
local r,re=request("POST",base.."v1internal:fetchAvailableModels",h,pl,false,{response={mode="json_select",keep={{"models","*","displayName"},{"models","*","quotaInfo"},{"error"}},max_output_bytes=16384,max_download_bytes=1048576}},true)
local s,se=request("POST",base.."v1internal:retrieveUserQuotaSummary",h,pl,true)
local ms={}
local function id(key)
local tag={}
for i=1,#key do local b=string.byte(key,i)
if(b>=48 and b<=57)or(b>=65 and b<=90)or(b>=97 and b<=122)or b==45 then tag[#tag+1]=string.char(b)
else tag[#tag+1]=string.format("_%02x",b)end
end
return table.concat(tag)
end
for key,model in pairs(r and r.models or{})do
local q=model.quotaInfo
if type(q)=="table" then
local left
if q.remainingFraction~=nil then
if type(q.remainingFraction)~="number" then ctx.fail("RESPONSE_SCHEMA")end
left=q.remainingFraction*100
end
ms[#ms+1]={tag="model."..id(key),label=model.displayName or key,value=left,unit="%",remaining_percent=left,reset_at=q.resetTime,pool=key,status=left and "ok" or "unavailable"}
end
end
local paid=object(d.paidTier)
for _,credit in ipairs(paid.availableCredits or{})do
if type(credit.creditType)~="string" then ctx.fail("RESPONSE_SCHEMA")end
local amount=tonumber(credit.creditAmount)
if credit.creditAmount~=nil and(not amount or amount<0)then ctx.fail("RESPONSE_SCHEMA")end
ms[#ms+1]={tag="credit."..id(credit.creditType),label=credit.creditType,value=amount,unit="credits",pool="credits",status=amount and "ok" or "unavailable"}
end
local function array(t)
if type(t)~="table" then return false end
for k in pairs(t)do if type(k)~="number" then return false end end
return true
end
local buckets={}
if s then
if not array(s.groups)then se="RESPONSE_SCHEMA"
else
for _,group in ipairs(s.groups)do
if type(group)~="table" or not array(group.buckets)then se="RESPONSE_SCHEMA";break end
for _,q in ipairs(group.buckets)do
if type(q)~="table" or type(q.bucketId)~="string" or q.bucketId=="" or type(q.remainingFraction)~="number" or q.remainingFraction<0 or q.remainingFraction>1 then se="RESPONSE_SCHEMA";break end
local window=q.window or q.period
local names={["5h"]="5H",weekly="week",monthly="month"}
window=names[window]or window
if not window then for suffix,name in pairs(names)do local tail=q.bucketId:sub(-#suffix-1);if tail=="-"..suffix or tail==":"..suffix then window=name;break end end end
local seconds=tonumber(q.periodSeconds or q.windowSeconds or q.limitWindowSeconds)
if not seconds then seconds=window=="5H" and 18000 or window=="week" and 604800 or window=="month" and 2592000 or nil end
local left=q.remainingFraction*100
buckets[#buckets+1]={tag="quota."..id(q.bucketId),label=q.displayName or q.bucketId,value=left,unit="%",remaining_percent=left,reset_at=q.resetTime,pool=q.bucketId,window=window,period_seconds=seconds}
end
if se then break end
end
if not se then for _,m in ipairs(buckets)do ms[#ms+1]=m end end
end
end
if re and(se or #buckets==0)then ctx.fail(se or re)end
if #ms==0 then ctx.fail("QUOTA_MISSING")end
local rank={q=1,c=2,m=3}
table.sort(ms,function(a,b)local x,y=rank[a.tag:sub(1,1)],rank[b.tag:sub(1,1)];return x==y and a.tag<b.tag or x<y end)
local status=re and "MODELS_"..re or se and "SUMMARY_"..se or "ok"
if #ms>32 then for i=#ms,33,-1 do ms[i]=nil end;if status=="ok" then status="METRICS_TRUNCATED" end end
local tier=paid.id or current.id
return{metrics=ms,status=status,subscription=type(tier)=="string" and{plan=tier}or nil}
end

