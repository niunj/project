// The preview contains one pulse. Its time origin is the first received sample.
export function drawPulse(canvas:HTMLCanvasElement,iq:[number,number][],rate:number,channel:string) {
  canvas.width=1440; canvas.height=690;
  const ctx=canvas.getContext('2d')!, x0=125,y0=62,w=1260,h=540;
  const peak=iq.reduce((v,[i,q])=>Math.max(v,Math.abs(i),Math.abs(q)),0)||1;
  const colors=['#6ae8de','#ffb36f'];
  ctx.fillStyle='#07141e'; ctx.fillRect(0,0,canvas.width,canvas.height);
  ctx.font='21px system-ui'; ctx.textBaseline='middle';
  if(channel!=='q'){ctx.fillStyle=colors[0];ctx.fillText('I  同相',x0,27);}
  if(channel!=='i'){ctx.fillStyle=colors[1];ctx.fillText('Q  正交',channel==='q'?x0:x0+120,27);}
  ctx.textAlign='right';ctx.fillStyle='#a5bdc9';ctx.fillText('相对幅度',x0+w,27);
  for(let k=0;k<=8;k++){
    const x=x0+w*k/8,y=y0+h*k/8;
    ctx.strokeStyle='#213644';ctx.beginPath();ctx.moveTo(x,y0);ctx.lineTo(x,y0+h);ctx.stroke();
    ctx.strokeStyle=k===4?'#5b7182':'#213644';
    ctx.beginPath();ctx.moveTo(x0,y);ctx.lineTo(x0+w,y);ctx.stroke();
    ctx.textAlign='right';ctx.fillText(String(+(peak*(1-k/4)).toPrecision(3)),x0-12,y);
    const point=(iq.length-1)*k/8;
    ctx.textAlign='center';ctx.fillText(String(+(rate>0?point*1e6/rate:point).toPrecision(4)),x,y0+h+28);
  }
  ctx.fillText(rate>0?'相对首个采样点的时间 (μs)':'采样序号',x0+w/2,668);
  colors.forEach((color,index)=>{
    if((channel==='i'&&index===1)||(channel==='q'&&index===0))return;
    ctx.strokeStyle=color;ctx.lineWidth=2;ctx.beginPath();
    iq.forEach((pair,i)=>ctx.lineTo(x0+w*i/Math.max(1,iq.length-1),y0+h*(1-pair[index]/peak)/2));
    ctx.stroke();
  });
}
