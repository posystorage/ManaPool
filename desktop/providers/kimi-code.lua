return function(ctx)
  local r=ctx.get("https://api.kimi.com/coding/v1/usages",{Authorization="Bearer "..ctx.credentials.api_key,Accept="application/json"})
  if type(r)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local metrics={}
  local function add(tag,label,detail,seconds,window)
    if type(detail)~="table" then return end
    local limit=tonumber(detail.limit)
    local used=tonumber(detail.used)
    local remaining=tonumber(detail.remaining)
    if not limit or limit<=0 or (not used and not remaining) then return end
    if used and (used<0 or used>limit) then ctx.fail("RESPONSE_SCHEMA") end
    if remaining and (remaining<0 or remaining>limit) then ctx.fail("RESPONSE_SCHEMA") end
    if used and remaining and math.abs(used+remaining-limit)>0.000001 then ctx.fail("RESPONSE_SCHEMA") end
    if not remaining then remaining=limit-used end
    local left=remaining*100/limit
    local reset=detail.resetTime
    if reset~=nil and type(reset)~="string" then ctx.fail("RESPONSE_SCHEMA") end
    metrics[#metrics+1]={tag=tag,label=label,value=left,unit="%",remaining_percent=left,reset_at=reset,pool=tag,period_seconds=seconds,window=window}
  end
  add("usage","订阅额度",r.usage,nil,nil)
  if r.limits~=nil and type(r.limits)~="table" then ctx.fail("RESPONSE_SCHEMA") end
  local units={TIME_UNIT_MINUTE=60,TIME_UNIT_HOUR=3600,TIME_UNIT_DAY=86400,TIME_UNIT_WEEK=604800}
  for _,item in ipairs(r.limits or {}) do
    if type(item)~="table" or type(item.window)~="table" then ctx.fail("RESPONSE_SCHEMA") end
    local duration=tonumber(item.window.duration)
    local multiplier=units[item.window.timeUnit]
    if duration and duration>0 and duration%1==0 and multiplier then
      local seconds=duration*multiplier
      local seconds_text=string.format("%.0f",seconds)
      local label
      if seconds==604800 then
        label="每周额度"
      elseif seconds%86400==0 then
        label=string.format("%.0f 天额度",seconds/86400)
      elseif seconds%3600==0 then
        label=string.format("%.0f 小时额度",seconds/3600)
      else
        label=string.format("%.0f 分钟额度",seconds/60)
      end
      add("window."..seconds_text,label,item.detail,seconds,seconds_text.."s")
    end
  end
  if #metrics==0 then ctx.fail("QUOTA_MISSING") end
  local result={metrics=metrics}
  if type(r.user)=="table" and type(r.user.membership)=="table" then
    local plan=r.user.membership.level
    if type(plan)=="string" and #plan>0 and #plan<=96 then result.subscription={plan=plan} end
  end
  return result
end
