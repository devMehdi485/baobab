const {chromium}=require('playwright');(async()=>{const b=await chromium.launch();for(const i of [1,2,3,4]){const p=await (await b.newContext()).newPage();await p.goto('file://'+__dirname+`/p${i}.html`);}
console.log('ready');setTimeout(()=>b.close(),22000)})()
