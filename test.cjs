const fs=require('fs'),vm=require('vm'),assert=require('assert/strict');
const html=fs.readFileSync(__dirname+'/dashboard.html','utf8');
class Element{
 constructor(){this.value='';this.children=[]}
 set textContent(x){this.children=[];this.text=String(x)}
 get textContent(){return this.text}
 append(...xs){this.children.push(...xs)}
 setAttribute(k,v){this[k]=v}
}
const nodes=new Map([...html.matchAll(/ id="([^"]+)"/g)].map(x=>[x[1],new Element()]));
const document={hidden:true,addEventListener(){},getElementById:id=>nodes.get(id),createElement:()=>new Element()};
const ctx=vm.createContext({document,assert,clearTimeout,setTimeout,AbortController});
vm.runInContext(html.split('<script>')[1].split('</script>')[0],ctx);
vm.runInContext("const s={v:2,wan:1,ap:'<demo>',ssid:'upstream',up:2,down:1024,upBytes:300,downBytes:4096,used:24,cap:96,last:2,fullAge:-1,uptime:500,listOk:1,clients:[{name:'phone',self:1,mac:'M',ip:'192.168.43.4',flows:1,up:2,down:4,upBytes:12,downBytes:77,age:1}]};render(s);assert.equal($('bar').value,25);assert.equal($('ap').textContent,s.ap);assert.equal($('devices').children.length,1);assert.equal($('down').textContent,'1.0 KiB/s');$('search').value='nohit';devices();assert.equal($('devices').children.length,0);render({...s,clients:[]});assert.match($('events').textContent,/离开/);assert(!/phone|demo|upstream|192[.]168/.test(JSON.stringify(report(s))));for(let i=0;i<40;i++)render(s);assert.equal(samples.length,30);render({...s,uptime:1,wan:0});assert.equal(samples.length,1);assert.match($('advice').textContent,/未就绪/)",ctx);
console.log('PASS: offline dashboard mock, status, traffic, filtering, device events, redaction, chart bound, reboot, WAN offline');
