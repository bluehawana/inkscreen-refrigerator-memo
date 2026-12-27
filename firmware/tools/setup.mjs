// Draws the Wi-Fi setup picture. Run through make_setup.sh.
import fs from 'fs'; import {Canvas,W} from '../../service/src/canvas.js';
const [q,pass,out]=[JSON.parse(fs.readFileSync(process.argv[2])),process.argv[3],process.argv[4]],c=new Canvas();
c.rect(0,0,W,36); c.text('Wi-Fi setup',12,26,'b22',{black:false});
[['1. Scan to join',q[0]],['2. If no page opens',q[1]]].forEach(([t,m],k)=>{const cx=100+k*200,s=Math.floor(150/m.length),o=Math.round(cx-m.length*s/2);c.text(t,cx,62,'b16',{align:'center'});m.forEach((r,y)=>r.forEach((v,x)=>v&&c.rect(o+x*s,78+y*s,s,s)));});
c.text('Fridge-Setup',100,254,'r16',{align:'center'}); c.text('Password: '+pass,100,274,'r16',{align:'center'}); c.text('http://192.168.4.1',300,254,'r16',{align:'center'});
fs.writeFileSync(out,c.buf);
