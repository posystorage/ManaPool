local function enc(s) local t={};for i=1,#s do local b=string.byte(s,i);if (b>=48 and b<=57) or (b>=65 and b<=90) or (b>=97 and b<=122) or b==45 or b==46 or b==95 or b==126 then t[#t+1]=string.char(b) else t[#t+1]=string.format("%%%02X",b) end end;return table.concat(t) end
return function(ctx)
  local c=ctx.credentials
  if type(c.client_version)~="string" or c.client_version=="" then ctx.fail("CLIENT_METADATA_REQUIRED") end
  local renewed=false
  local function renew()
    if renewed then ctx.fail("AUTH_REQUIRED") end
    renewed=true
    if c.refresh_owner=="device" then ctx.fail("AUTH_REFRESH_DEVICE_REQUIRED") end
    if not c.refresh_token or not c.client_id then ctx.fail("AUTH_BINDING_REQUIRED") end
    if c.token_url and c.token_url~="https://auth.x.ai/oauth2/token" then ctx.fail("AUTH_BINDING_REQUIRED") end
    local r=ctx.request("POST","https://auth.x.ai/oauth2/token",{["Content-Type"]="application/x-www-form-urlencoded",Accept="application/json"},"grant_type=refresh_token&client_id="..enc(c.client_id).."&refresh_token="..enc(c.refresh_token))
    if r.status==429 then ctx.fail("AUTH_REFRESH_RATE_LIMITED") end
    if r.status>=500 then ctx.fail("HTTP_STATUS") end
    if r.status~=200 or type(r.body)~="table" or type(r.body.access_token)~="string" or r.body.access_token=="" then ctx.fail("AUTH_REQUIRED") end
    local n={};for k,v in pairs(c) do n[k]=v end
    n.access_token=r.body.access_token
    local rt=r.body.refresh_token
    if type(rt)=="string" and rt~="" then n.refresh_token=rt end
    local ttl=tonumber(r.body.expires_in);n.expires_at=ttl and ctx.now+ttl or nil
    ctx.commit_credentials(n);c=n
  end
  if not c.access_token or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then renew() end
  local function get()
    return ctx.request("GET","https://cli-chat-proxy.grok.com/v1/billing?format=credits",{Authorization="Bearer "..c.access_token,Accept="application/json",["x-xai-token-auth"]="xai-grok-cli",["x-grok-cli-version"]=c.client_version,["x-grok-client-version"]=c.client_version,["x-grok-client-surface"]="grok-cli",["x-grok-client-identifier"]="cockpit-tools",["User-Agent"]="grok-cli/"..c.client_version})
  end
  local r=get();if r.status==401 then renew();r=get() end
  if r.status==401 then ctx.fail("AUTH_REQUIRED") end
  if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
  if r.status==429 then ctx.fail("RATE_LIMIT") end
  if r.status~=200 then ctx.fail("HTTP_STATUS") end
  if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local b=r.body;local config=b.config or b;local period=config.currentPeriod or {};local metrics={};local partial=false
  local function num(v) if type(v)=="table" then return tonumber(v.val) end return tonumber(v) end
  local function bag(q,tag,label,depth)
    depth=depth or 0;if depth>4 then partial=true;return end
    if type(q)~="table" then return end
    if q[1] or q.bags or q.items then for i,v in ipairs(q.bags or q.items or q) do if i<=8 then bag(v,tag.."."..i,label.." "..i,depth+1) else partial=true;break end end;return end
    local total=num(q.total or q.limit or q.cap or q.allocation or q.amount)
    local used=num(q.used or q.spent or q.consumed or q.usage)
    local left=num(q.remaining or q.balance or q.left)
    if not left and total and used then left=math.max(0,total-used) end
    if not total and not used and not left and type(q.usage)=="table" then
      if not (q.usagePercent or q.usedPercent) then return bag(q.usage,tag,label,depth+1) end
    end
    local p=num(q.usagePercent or q.usedPercent);p=p and 100-p or (left and total and total>0 and left/total*100 or nil)
    if p and (p<0 or p>100) then ctx.fail("RESPONSE_SCHEMA") end
    if left then metrics[#metrics+1]={tag=tag,label=label,value=left,unit="credits",remaining_percent=p,reset_at=period["end"],pool=tag}
    elseif p then metrics[#metrics+1]={tag=tag,label=label,value=p,unit="%",remaining_percent=p,reset_at=period["end"],pool=tag}
    elseif used then metrics[#metrics+1]={tag=tag..".used",label=label.." used",value=used,unit="credits",pool=tag} end
  end
  for _,key in ipairs({"sharedPool","weeklyCredits","subscriptionCredits","includedCredits"}) do bag(config[key],key,key) end
  if config.isUnifiedBillingUser~=true then
    bag(config.credits or b.credits,"credits","Credits");bag(b.creditBalance,"creditBalance","Credit balance");bag(b.usage,"usage","Usage")
    local total=num(config.monthlyLimit);local used=num(config.used)
    if total and used then local left=math.max(0,total-used)/100;metrics[#metrics+1]={tag="legacy.monthly",label="Monthly balance",value=left,unit="USD",remaining_percent=total>0 and math.min(100,left*10000/total) or nil,pool="legacy.monthly",reset_at=period["end"]} end
  end
  local p=num(config.creditUsagePercent or config.credit_usage_percent)
  if p then if p<0 or p>100 then ctx.fail("RESPONSE_SCHEMA") end;metrics[#metrics+1]={tag="overall",label="Overall",value=100-p,unit="%",remaining_percent=100-p,pool="overall",reset_at=period["end"]} end
  local products={}
  local items=config.productUsage or config.product_usage or config.products or {}
  local keys={};for k in pairs(items) do keys[#keys+1]=k end
  table.sort(keys)
  for i,key in ipairs(keys) do
    if i>12 then partial=true;break end
    local q=items[key]
    if type(q)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local id=q.product or q.name or q.productName or q.productId or (type(key)=="string" and key);local tag="product."..i
    if type(id)=="string" then local t={};for j=1,#id do t[#t+1]=string.format("%02x",string.byte(id,j)) end;tag="product.id."..table.concat(t)
      if #tag>48 then local h=0;for j=1,#id do h=(h*131+string.byte(id,j))%4294967296 end;tag="product.hash."..string.format("%08x",math.floor(h)) end
    end
    products[tag]=(products[tag] or 0)+1;if products[tag]>1 then tag=tag.."."..products[tag] end
    bag(q,tag,id or ("Product "..i))
  end
  for _,key in ipairs({"onDemandUsed","onDemandCap","prepaidBalance"}) do local v=num(b[key] or config[key]);if v then metrics[#metrics+1]={tag=key,label=key,value=v/100,unit="USD",pool=key} end end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  while #metrics>32 do table.remove(metrics);partial=true end
  local plan=b.subscription_tier or b.subscriptionTier or config.subscriptionTier
  return {metrics=metrics,status=partial and "partial" or nil,subscription=plan and {plan=plan} or nil}
end
