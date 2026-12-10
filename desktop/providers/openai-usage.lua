return function(ctx)
  local key = ctx.credentials.api_key
  if type(key) ~= "string" or key == "" then ctx.fail("AUTH_REQUIRED") end
  local now = tonumber(ctx.now)
  if not now or now < 1700000000 then ctx.fail("TIME_NOT_SYNCED") end
  local day = math.floor(now / 86400)
  local year = 1970
  local function leap(y) return y % 4 == 0 and (y % 100 ~= 0 or y % 400 == 0) end
  while true do
    local days = leap(year) and 366 or 365
    if day < days then break end
    day = day - days
    year = year + 1
  end
  local months = {31, leap(year) and 29 or 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}
  local month = 1
  while day >= months[month] do
    day = day - months[month]
    month = month + 1
  end
  local start = (math.floor(now / 86400) - day) * 86400
  local finish = (math.floor(now / 86400) + 1) * 86400
  local headers = {Authorization = "Bearer " .. key}
  local function encode(value)
    local encoded = {}
    for index = 1, #value do
      local byte = string.byte(value, index)
      local safe = (byte >= 48 and byte <= 57) or (byte >= 65 and byte <= 90) or (byte >= 97 and byte <= 122) or byte == 45 or byte == 46 or byte == 95 or byte == 126
      encoded[#encoded + 1] = safe and string.char(byte) or string.format("%%%02X", byte)
    end
    return table.concat(encoded)
  end
  local function pages(path, consume)
    local base = "https://api.openai.com/v1/organization/" .. path .. "?start_time=" .. start .. "&end_time=" .. finish .. "&bucket_width=1d&limit=31"
    local seen = {}
    local buckets = {}
    local cursor
    for _ = 1, 4 do
      local url = base .. (cursor and "&page=" .. encode(cursor) or "")
      local response = ctx.get(url, headers)
      if type(response) ~= "table" or type(response.data) ~= "table" or type(response.has_more) ~= "boolean" then ctx.fail("RESPONSE_SCHEMA") end
      for _, bucket in ipairs(response.data) do
        if type(bucket) ~= "table" or type(bucket.results) ~= "table" or type(bucket.start_time) ~= "number" or type(bucket.end_time) ~= "number" or bucket.start_time < start or bucket.end_time > finish or bucket.end_time <= bucket.start_time or buckets[bucket.start_time] then ctx.fail("RESPONSE_SCHEMA") end
        buckets[bucket.start_time] = true
        for _, item in ipairs(bucket.results) do consume(item) end
      end
      if not response.has_more then return end
      cursor = response.next_page
      if type(cursor) ~= "string" or cursor == "" or seen[cursor] then ctx.fail("PAGINATION_INVALID") end
      seen[cursor] = true
    end
    ctx.fail("PAGINATION_LIMIT")
  end
  local costs = {}
  pages("costs", function(item)
    local amount = type(item) == "table" and item.amount
    local value = type(amount) == "table" and amount.value
    local currency = type(amount) == "table" and amount.currency
    if type(value) ~= "number" or value ~= value or type(currency) ~= "string" or #currency ~= 3 then ctx.fail("RESPONSE_SCHEMA") end
    for index = 1, 3 do
      local byte = string.byte(currency, index)
      if not ((byte >= 65 and byte <= 90) or (byte >= 97 and byte <= 122)) then ctx.fail("RESPONSE_SCHEMA") end
    end
    currency = currency:upper()
    costs[currency] = (costs[currency] or 0) + value
  end)
  local input, output, requests = 0, 0, 0
  pages("usage/completions", function(item)
    if type(item) ~= "table" or type(item.input_tokens) ~= "number" or type(item.output_tokens) ~= "number" or type(item.num_model_requests) ~= "number" or item.input_tokens < 0 or item.output_tokens < 0 or item.num_model_requests < 0 then ctx.fail("RESPONSE_SCHEMA") end
    input = input + item.input_tokens
    output = output + item.output_tokens
    requests = requests + item.num_model_requests
  end)
  local metrics = {}
  for currency, amount in pairs(costs) do
    metrics[#metrics + 1] = {tag = "cost." .. currency, label = "本月费用 " .. currency, value = amount, unit = currency}
  end
  if #metrics == 0 then
    metrics[#metrics + 1] = {tag = "cost.none", label = "本月费用", value = "无已报告费用", unit = ""}
  end
  metrics[#metrics + 1] = {tag = "completions.input", label = "Completions 输入", value = input, unit = "tokens"}
  metrics[#metrics + 1] = {tag = "completions.output", label = "Completions 输出", value = output, unit = "tokens"}
  metrics[#metrics + 1] = {tag = "completions.requests", label = "Completions 请求", value = requests, unit = "次"}
  if #metrics > 32 then ctx.fail("QUOTA_MISSING") end
  table.sort(metrics, function(a, b)
    local ac = a.tag:sub(1, 5) == "cost."
    local bc = b.tag:sub(1, 5) == "cost."
    if ac ~= bc then return ac end
    return a.tag < b.tag
  end)
  return {metrics = metrics, status = "UTC 本月，含今日未完成数据"}
end
