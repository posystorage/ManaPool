local function enc(s)
local t={}
for i=1,#s do
local b=string.byte(s,i)
if(b>=48 and b<=57)or(b>=65 and b<=90)or(b>=97 and b<=122)or b==45 or b==46 or b==95 or b==126 then t[#t+1]=string.char(b) else t[#t+1]=string.format("%%%02X",b)end end return table.concat(t) end
local function trim(s)
local a,b=1,#s
while a<=b and string.byte(s,a)<=32 do a=a+1 end
while b>=a and string.byte(s,b)<=32 do b=b-1 end return string.sub(s,a,b) end
local floor=math.floor
local function ep(v)
local function ds(s)
for i=1,#s do local b=string.byte(s,i);if b<48 or b>57 then return false end end return #s>0 end
if type(v)=="string"then v=trim(v);if ds(v)then v=tonumber(v)end end
if type(v)=="number"then
if v~=v or v<0 or v%1~=0 then return end
if v>1000000000000 then v=floor(v/1000)end
return v<=253402300799 and v or nil end
if type(v)~="string"or#v<20 then return end
local sub=string.sub
if sub(v,5,5)~="-"or sub(v,8,8)~="-"or sub(v,11,11):lower()~="t"or sub(v,14,14)~=":"or sub(v,17,17)~=":"then return end
local f={}
for i,p in ipairs({1,6,9,12,15,18})do
local s=sub(v,p,p+(i==1 and 3 or 1));if not ds(s)then return end;f[i]=tonumber(s)end
local y,m,d,h,mi,se=table.unpack(f)
local days={31,28,31,30,31,30,31,31,30,31,30,31}
if y%4==0 and(y%100~=0 or y%400==0)then days[2]=29 end
if y<1970 or y>9999 or m<1 or m>12 or d<1 or d>days[m]or h>23 or mi>59 or se>59 then return end
local i=20
if sub(v,i,i)=="."then i=i+1;local start=i;while ds(sub(v,i,i))do i=i+1 end;if start==i then return end end
local zone=sub(v,i);local offset=0
if zone:lower()~="z"then
local sign=sub(zone,1,1);local zh,zm=sub(zone,2,3),sub(zone,5,6)
if#zone~=6 or(sign~="+"and sign~="-")or sub(zone,4,4)~=":"or not ds(zh)or not ds(zm)then return end zh,zm=tonumber(zh),tonumber(zm);if zh>23 or zm>59 then return end offset=(zh*60+zm)*60*(sign=="+"and 1 or-1) end y=y-(m<=2 and 1 or 0);local era=floor(y/400);y=y-era*400
local date=era*146097+y*365+floor(y/4)-floor(y/100)+floor((153*(m+(m>2 and-3 or 9))+2)/5)+d-1-719468
local result=date*86400+h*3600+mi*60+se-offset return result>=0 and result<=253402300799 and result end
return function(ctx)
local c=ctx.credentials
local function call(opt,...)return (opt and ctx.optional_request or ctx.request)(...)end
local function renew(opt)
if c.refresh_owner=="device"then if opt then return false end;ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED")end
if not c.refresh_token or not c.client_id then
if opt then return false end;ctx.fail("AUTH_REQUIRED")end
local f={grant_type="refresh_token",refresh_token=c.refresh_token,client_id=c.client_id}
if c.client_secret then f.client_secret=c.client_secret end
local t={}
for k,v in pairs(f)do t[#t+1]=enc(k).."="..enc(v)end
local hdr={["Content-Type"]="application/x-www-form-urlencoded"}
local r,e=call(opt,"POST","https://auth.openai.com/oauth/token",hdr,table.concat(t,"&"))
if not r then return false,e end
local token=type(r.body)=="table"and r.body.access_token
if r.status~=200 or type(token)~="string"or token==""then
e=ctx.oauth_error and ctx.oauth_error(r)or"HTTP_STATUS"
if opt then return false,e end;ctx.fail(e)end
local next={}
for k,v in pairs(c)do next[k]=v end next.access_token=token
if r.body.refresh_token then next.refresh_token=r.body.refresh_token end next.expires_at=ctx.now+(tonumber(r.body.expires_in)or 3600) ctx.commit_credentials(next) c=next return true end
local function request(method,url,hdr,body,opt)
local expiry=tonumber(c.expires_at)
if not c.access_token or c.access_token==""or(expiry and expiry<=ctx.now)then renew()
elseif expiry and expiry<=ctx.now+60 and c.refresh_token and c.client_id and c.refresh_owner~="device"then renew()end hdr=hdr or{};hdr.Authorization="Bearer "..c.access_token
local r,e=call(opt,method,url,hdr,body)
if r and r.status==401 then
local ok,err=renew(opt)
if not ok then return nil,err or "HTTP_UNAUTHORIZED"end
hdr.Authorization="Bearer "..c.access_token;r,e=call(opt,method,url,hdr,body)end
if not r then return nil,e end
if opt then
if r.status<200 or r.status>=300 then
local names={[401]="HTTP_UNAUTHORIZED",[403]="HTTP_FORBIDDEN",[429]="HTTP_RATE_LIMITED"} return nil,names[r.status]or(r.status>=500 and"HTTP_SERVER_ERROR"or r.status>=400 and"HTTP_CLIENT_ERROR"or"HTTP_STATUS") end
if type(r.body)~="table"then return nil,"RESPONSE_SCHEMA"end return r.body end
if r.status==401 then ctx.fail("AUTH_REQUIRED")end
if r.status==429 then ctx.fail("RATE_LIMIT")end
if r.status<200 or r.status>=300 then ctx.fail("HTTP_STATUS")end
if type(r.body)~="table"then ctx.fail("RESPONSE_SCHEMA")end return r.body end
local h={}
if c.account_id and c.account_id~=""then h["ChatGPT-Account-Id"]=c.account_id end
local base="https://chatgpt.com/backend-api/wham/"
local r=request("GET",base.."usage",h)
local metrics={}
local function windows(pool,limit)
if type(limit)~="table"then return end
for _,key in ipairs({"primary_window","secondary_window"})do
local w=limit[key]
if type(w)=="table"then
local left
if w.used_percent~=nil then
if type(w.used_percent)~="number"then ctx.fail("RESPONSE_SCHEMA")end left=100-w.used_percent end
local window=key
local seconds=w.limit_window_seconds
if seconds==18000 then window="5H" elseif seconds==604800 then window="week" elseif type(seconds)=="number"then window=floor(seconds).."s"end
local reset=w.reset_at
if reset==nil and type(w.reset_after_seconds)=="number"and w.reset_after_seconds>=0 then reset=ctx.now+w.reset_after_seconds end
local pl=pool=="general"and"通用"or pool=="code_review"and"代码审查"or pool
metrics[#metrics+1]={tag=pool.."."..key,label=pl.." "..window,value=left,unit="%",remaining_percent=left,reset_at=reset,pool=pool,window=window,period_seconds=seconds,status=left and"ok"or"unavailable"} end end end windows("general",r.rate_limit) windows("code_review",r.code_review_rate_limit)
for _,limit in ipairs(r.additional_rate_limits or{})do
local key=limit.limit_name or limit.metered_feature
if type(key)~="string"or key==""then ctx.fail("RESPONSE_SCHEMA")end
local tag={}
for i=1,#key do
local b=string.byte(key,i)
if(b>=48 and b<=57)or(b>=65 and b<=90)or(b>=97 and b<=122)or b==45 then tag[#tag+1]=string.char(b) else tag[#tag+1]=string.format("_%02x",b)end end windows("special."..table.concat(tag),limit.rate_limit or limit) end
local credits=r.rate_limit_reset_credits
local ce
if type(credits)=="table"and credits.available_count~=nil then
if type(credits.available_count)~="number"or credits.available_count<0 or credits.available_count%1~=0 then ctx.fail("RESPONSE_SCHEMA")end metrics[#metrics+1]={tag="reset_credits.available_count",label="重置卡",value=credits.available_count,unit="次",pool="reset_credits"}
if credits.available_count>0 then
local dt;dt,ce=request("GET",base.."rate-limit-reset-credits",h,nil,true)
if dt then
local data=type(dt.data)=="table"and dt.data or{}
local rows=dt.credits;if rows==nil then rows=data.credits end
if type(rows)~="table"then ce="RESPONSE_SCHEMA" else
local first
local spent={used=true,redeemed=true,consumed=true,expired=true}
for k in pairs(rows)do
if type(k)~="number"or k%1~=0 or k<1 or k>#rows then ce="RESPONSE_SCHEMA"end end
for _,item in ipairs(rows)do
if type(item)=="table"then
local state=trim(tostring(item.status or""));if state==""then state=trim(tostring(item.state or""))end
local expiry=ep(item.expires_at)or ep(item.expire_at)or ep(item.expiresAt)
local used=ep(item.redeemed_at)or ep(item.used_at)or ep(item.consumed_at)or ep(item.redeemedAt)
if expiry and expiry>ctx.now and not used and item.used~=true and item.redeemed~=true and item.consumed~=true and item.expired~=true and not spent[state:lower()]then
if not first or expiry<first then first=expiry end end end end
if first and not ce then metrics[#metrics+1]={tag="reset_credits.next_expires_at",label="最早到期",value=first,unit="timestamp",pool="reset_credits"}end end end end end
if#metrics==0 then ctx.fail("QUOTA_MISSING")end table.sort(metrics,function(a,b)return a.tag<b.tag end)
local plan=r.plan_type
return{metrics=metrics,subscription=type(plan)=="string"and plan~=""and{plan=plan}or nil,status=ce and"RESET_CREDITS_"..ce or"ok"} end

