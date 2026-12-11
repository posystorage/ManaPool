return function(ctx)
  local c=ctx.credentials
  if c.provider and c.provider~="zcode" and c.provider~="zai" and c.provider~="bigmodel" then ctx.fail("PROVIDER_MISMATCH") end
  local token=c.zcode_jwt_token or (c.auth_method=="zcode-jwt" and c.access_token)
  if not token or token=="" then ctx.fail("AUTH_METHOD_MISMATCH") end
  if tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now then ctx.fail("AUTH_RELOGIN_REQUIRED") end
  if type(c.app_version)~="string" or #c.app_version==0 or #c.app_version>48 then ctx.fail("CLIENT_METADATA_REQUIRED") end
  for i=1,#c.app_version do local b=string.byte(c.app_version,i);if not ((b>=48 and b<=57) or (b>=65 and b<=90) or (b>=97 and b<=122) or b==45 or b==46) then ctx.fail("CLIENT_METADATA_REQUIRED") end end
  local h={Authorization="Bearer "..token,Accept="application/json",["User-Agent"]="ZCode/"..c.app_version,["http-referer"]="https://zcode.z.ai",["x-zcode-app-version"]=c.app_version,["x-title"]="Z Code@electron",["x-release-channel"]="production"}
  for field,header in pairs({platform="x-platform",client_language="x-client-language",client_timezone="x-client-timezone",os_category="x-os-category",os_version="x-os-version",device_mid="x-device-mid"}) do if c[field] then h[header]=c[field] end end
  local r=ctx.request("GET","https://zcode.z.ai/api/v1/zcode-plan/billing/balance?app_version="..c.app_version,h)
  if r.status==401 then ctx.fail("AUTH_RELOGIN_REQUIRED") end
  if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status~=200 then ctx.fail("HTTP_STATUS") end
  if type(r.body)~="table" or tonumber(r.body.code)~=0 or type(r.body.data)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local data=r.body.data;local metrics={};local partial=false;local identities={}
  if data.balances~=nil and type(data.balances)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  for i,b in ipairs(type(data.balances)=="table" and data.balances or {}) do
    if i>24 then partial=true;break end
    if type(b)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local identity=b.balance_id or b.id or b.plan_id;local id=identity or i;local tag="balance."..i
    if identity~=nil and type(id)=="number" then id=string.format("%.17g",id) end
    if identity~=nil then local t={};for j=1,#tostring(id) do t[#t+1]=string.format("%02x",string.byte(tostring(id),j)) end;tag="balance.id."..table.concat(t) end
    if #tag>48 then local h=0;for j=1,#tostring(id) do h=(h*131+string.byte(tostring(id),j))%4294967296 end;tag="balance.hash."..string.format("%08x",math.floor(h)) end
    identities[tag]=(identities[tag] or 0)+1;if identities[tag]>1 then tag=tag.."."..identities[tag] end
    local total=tonumber(b.total_units);local used=tonumber(b.used_units)
    local remaining=tonumber(b.remaining_units or b.available_units)
    if not remaining and total and used then remaining=math.max(0,total-used) end
    if remaining then metrics[#metrics+1]={tag=tag,label=tostring(b.show_name or b.name or b.plan_id or ("Balance "..i)),value=remaining,unit="units",pool=tag,remaining_percent=total and total>0 and math.max(0,math.min(100,remaining/total*100)) or nil}
    elseif used then metrics[#metrics+1]={tag=tag..".used",label="Used "..i,value=used,unit="units",pool=tag} end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  local plan
  if data.plans~=nil and type(data.plans)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  for _,p in ipairs(type(data.plans)=="table" and data.plans or {}) do
    if type(p)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    if not plan and p.status=="active" then
      local value=p.name or p.plan_id
      if type(value)=="string" and #value>0 and #value<=96 then plan=value end
    end
  end
  return {metrics=metrics,status=partial and "partial" or nil,subscription=plan and {plan=plan} or nil}
end
