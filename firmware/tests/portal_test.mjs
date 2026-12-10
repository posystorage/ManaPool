import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';
const html=fs.readFileSync(new URL('../components/network/portal.html',import.meta.url),'utf8');
const code=html.slice(html.indexOf('<script>')+8,html.indexOf('</script>'));
const elements=new Map();
for(const id of ['message','status','form','scan','save','ssid','password','show','networks','connect']){
 const element={value:'',textContent:'',disabled:false,checked:false,type:'',style:{},options:[],listeners:{},
  addEventListener(kind,fn){this.listeners[kind]=fn},replaceChildren(...items){this.options=items},add(item){this.options.push(item)}};
 Object.defineProperty(element,'innerHTML',{set(){throw new Error('Untrusted HTML insertion')}});elements.set(id,element);
}
let poll, timerId=0;const calls=[];let status={state:2,saved:false,ip:'',message:'等待配置',scan_busy:false};let rejectConfig=false, failSession=true;
let token='01234567890123456789012345678901';
const context={document:{getElementById:id=>elements.get(id)},console,
 Option:function(text,value){this.text=text;this.value=value},
 setTimeout(fn,ms){if(ms===1000)queueMicrotask(fn);return ++timerId},clearTimeout(){},setInterval(fn){poll=fn;return 1},
 XMLHttpRequest:class{
  constructor(){this.headers={}}
  open(method,path){this.method=method;this.path=path}
  setRequestHeader(key,value){this.headers[key]=value}
  send(bodyData){
   const path=this.path,options={method:this.method,headers:this.headers,body:bodyData};
   calls.push({path,options});
   queueMicrotask(()=>{
    let body;let statusCode=200;
    if(path==='/api/session'){assert.equal(options.headers['X-AQM-Token'],undefined);if(failSession){this.onerror();return}body={token};}
    else if(options.headers['X-AQM-Token']!==token){statusCode=403;body={};}
    else if(path==='/api/status')body={...status};
    else if(path==='/api/scan')body=options.method==='POST'?{accepted:true}:{busy:false,networks:[{ssid:'家庭 WiFi',rssi:-46,secured:true},{ssid:'<img src=x onerror=alert(1)>',rssi:-70,secured:false}]};
    else if(path==='/api/config'){statusCode=rejectConfig?400:200;body=rejectConfig?{error:'密码无效'}:{accepted:true};}
    else body={};
    this.status=statusCode;this.responseText=JSON.stringify(body);this.onload();
   });
  }
 }};
vm.runInNewContext(code,context,{filename:'portal.html',timeout:2000});
for(let i=0;i<8;i++)await new Promise(resolve=>setImmediate(resolve));
assert.equal(elements.get('connect').disabled,true);
assert.match(elements.get('message').textContent,/正在重试/);
failSession=false;
await poll();
assert.equal(elements.get('status').textContent,'热点已开启');
assert.equal(elements.get('connect').disabled,false);
token='abcdefabcdefabcdefabcdefabcdefab12';
await poll();
assert.equal(elements.get('connect').disabled,true);
assert.match(elements.get('message').textContent,/\/api\/status HTTP 403/);
await poll();
assert.equal(elements.get('status').textContent,'热点已开启');
assert.equal(elements.get('connect').disabled,false);
status={...status,state:4,saved:true,ssid:'家庭 WiFi&a',ip:'192.168.1.10',message:'已连接'};
elements.get('password').value='typing draft';
await poll();
await poll();
assert.equal(elements.get('password').value,'typing draft');
await elements.get('scan').listeners.click();
assert.equal(elements.get('networks').options[1].value,'家庭 WiFi');
assert.equal(elements.get('networks').options[2].text.startsWith('<img'),true);
elements.get('ssid').value='家庭 WiFi&a';elements.get('password').value='pass+word123';
await elements.get('form').listeners.submit({preventDefault(){}});
const submitted=calls.find(c=>c.path==='/api/config');
const submittedBody=new URLSearchParams(submitted.options.body);
assert.equal(submittedBody.get('ssid'),'家庭 WiFi&a');
assert.equal(submittedBody.get('password'),'pass+word123');
status.connect_pending=true;
await poll();
assert.equal(elements.get('password').value,'pass+word123');
assert.equal(elements.get('connect').disabled,true);
status.connect_pending=false;
status.state=3;await poll();const count=calls.filter(c=>c.path==='/api/config').length;
await elements.get('form').listeners.submit({preventDefault(){}});
assert.equal(calls.filter(c=>c.path==='/api/config').length,count);
assert.equal(elements.get('connect').disabled,true);
status={...status,state:4,saved:false,ip:'192.168.1.10',message:'配置盘被占用'};await poll();
assert.equal(elements.get('save').style.display,'block');
await elements.get('save').listeners.click();assert(calls.some(c=>c.path==='/api/save'&&c.options.method==='POST'));
status.saved=true;await poll();assert.equal(elements.get('password').value,'');
assert.equal(elements.get('save').style.display,'none');
elements.get('password').value='another attempt';
await elements.get('form').listeners.submit({preventDefault(){}});
elements.get('password').value='new draft while saving';
elements.get('password').listeners.input();
await poll();
assert.equal(elements.get('password').value,'new draft while saving');
rejectConfig=true;await elements.get('form').listeners.submit({preventDefault(){}});
assert.match(elements.get('message').textContent,/密码无效/);
rejectConfig=false;
status={...status,state:5,saved:false,message:'连接失败'};
await poll();
elements.get('password').value='retry password';
await elements.get('form').listeners.submit({preventDefault(){}});
status.connect_pending=true;
await poll();
assert.equal(elements.get('password').value,'retry password');
status={...status,state:4,saved:true,connect_pending:false};
await poll();
assert.equal(elements.get('password').value,'');
console.log('PASS: portal session, scan, form encoding, queuing, save retry and protection of password edits');
