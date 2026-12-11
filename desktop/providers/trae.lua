-- Quota JWT only. DeviceProof refresh cannot be reproduced by this Lua runtime.
return function(ctx)
  local c=ctx.credentials
  local products={trae=true,["trae-solo"]=true,["trae-cn"]=true,["trae-solo-cn"]=true}
  if not products[c.provider] then ctx.fail("PROVIDER_MISMATCH") end
  local cn=c.provider=="trae-cn" or c.provider=="trae-solo-cn"
  local solo=c.provider=="trae-solo" or c.provider=="trae-solo-cn"
  if (c.product and c.product~=(solo and "solo" or "trae")) or c.client_id==(solo and "ono9krqynydwx5" or "en1oxy7wnw8j9n") then ctx.fail("PROVIDER_MISMATCH") end
  local region=c.routing_region or c.login_region or c.store_region
  local routes=cn and {CN="api.trae.cn",["CN-ICUBE"]="api.trae.com.cn"} or {NORMAL="grow-normal.trae.ai",SG="growsg-normal.trae.ai",US="growsg-normal.trae.ai",USTTP="grow-normal.traeapi.us"}
  if type(region)=="string" then region=string.upper(region) end
  if not routes[region] then ctx.fail("REGION_MISMATCH") end
  if not c.access_token or c.access_token=="" or (tonumber(c.expires_at) and tonumber(c.expires_at)<=ctx.now) then ctx.fail("AUTH_RELOGIN_REQUIRED") end
  local base="https://"..routes[region].."/trae/api/"..(cn and "v2" or "v1").."/pay/"
  local h={Authorization="Cloud-IDE-JWT "..c.access_token,Accept="application/json",["Content-Type"]="application/json",["User-Agent"]="Trae/1.0.0 antigravity-cockpit-tools"}
  local function post(path,body)
    local r=ctx.request("POST",base..path,h,body)
    if r.status==401 then ctx.fail("AUTH_RELOGIN_REQUIRED") end
    if r.status==403 then ctx.fail("ACCOUNT_FORBIDDEN") end
    if r.status==429 then ctx.fail("RATE_LIMIT") end
    if r.status~=200 then ctx.fail("HTTP_STATUS") end
    if type(r.body)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local b=r.body;if b.code and tonumber(b.code)~=0 then ctx.fail("RESPONSE_SCHEMA") end
    return b.data or b.Result or b.result or b.payload or b
  end
  local pay=post("ide_user_pay_status",{})
  local usage=post("ide_user_ent_usage",{require_usage=true})
  local metrics={};local seen={};local partial=false
  local function packs(root,source)
    for i,p in ipairs(root.user_entitlement_pack_list or {}) do
      if i>8 then partial=true;break end
      local e=p.entitlement_base_info or {};local extra=e.product_extra or {}
      local q=e.quota or (extra.subscription_extra or {}).quota or (extra.package_extra or {}).quota or {}
      local u=p.usage or {};local identity=tostring(e.entitlement_id or p.entitlement_id or e.product_id or i)
      local tag="pack."..identity;local status=tonumber(p.status or p.entitlement_status)
      if p.is_hide~=true and (not status or status==1) then
        for _,spec in ipairs({{"basic","basic_usage_limit","basic_usage_amount",cn and "units" or "USD"},{"bonus","bonus_usage_limit","bonus_usage_amount",cn and "units" or "USD"},{"fast","premium_model_fast_request_limit","premium_model_fast_amount","requests"}}) do
          local total=tonumber(q[spec[2]]);local used=tonumber(u[spec[3]]);local key=tag.."."..spec[1]
          -- The CN dashboard and usage endpoint may repeat the same pack. Keep first evidence.
          if not seen[key] and (total or used) then
            seen[key]=true
            if total==-1 then metrics[#metrics+1]={tag=key,label=key,value="Unlimited",unit="",status="unlimited",pool=tag}
            elseif total and used then local left=math.max(0,total-used);metrics[#metrics+1]={tag=key,label=key,value=left,unit=spec[4],remaining_percent=total>0 and math.min(100,left/total*100) or nil,pool=tag}
            elseif used then metrics[#metrics+1]={tag=key..".used",label=key.." used",value=used,unit=spec[4],pool=tag}
            else metrics[#metrics+1]={tag=key..".limit",label=key.." limit",value=total,unit=spec[4],pool=tag} end
          end
        end
        if tonumber(u.pay_go_amount) and not seen[tag..".paygo"] then seen[tag..".paygo"]=true;metrics[#metrics+1]={tag=tag..".paygo",label="Pay as you go",value=tonumber(u.pay_go_amount),unit="USD",pool=tag} end
      end
    end
  end
  packs(usage,"usage")
  if cn then packs(post("user_current_entitlement_list",{require_usage=true}),"dashboard") end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  while #metrics>32 do table.remove(metrics);partial=true end
  local plan=pay.user_pay_identity_str or pay.identityStr or (pay.detail or {}).user_pay_identity_str
  return {metrics=metrics,status=partial and "partial" or nil,subscription=plan and {plan=plan} or nil}
end
