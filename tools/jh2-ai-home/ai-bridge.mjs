import net from 'node:net';

const listenIp=process.env.JH2_AI_BRIDGE_LISTEN_IP||'';
const allowedIp=process.env.JH2_AI_BRIDGE_ALLOWED_IP||'';
function privateIPv4(value){
  if(net.isIP(value)!==4)return false;
  const [a,b]=value.split('.').map(Number);
  return a===10||(a===172&&b>=16&&b<=31)||(a===192&&b===168);
}
if(!privateIPv4(listenIp)||!privateIPv4(allowedIp)||listenIp===allowedIp){
  console.error('AI_BRIDGE_START_FAILED invalid_private_addresses');
  process.exit(1);
}
const server=net.createServer(client=>{
  const peer=String(client.remoteAddress||'').replace(/^::ffff:/,'');
  if(peer!==allowedIp){client.destroy();return;}
  const upstream=net.connect({host:'127.0.0.1',port:11434});
  client.pipe(upstream);
  upstream.pipe(client);
  client.on('error',()=>upstream.destroy());
  upstream.on('error',()=>client.destroy());
});
server.on('error',error=>{
  console.error('AI_BRIDGE_START_FAILED code='+(error.code||'unknown'));
  process.exit(1);
});
server.listen({host:listenIp,port:11434},()=>{
  console.log('AI_PRIVATE_BRIDGE_READY listen='+listenIp+':11434 allowed_peer='+allowedIp);
});
