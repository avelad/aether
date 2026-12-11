import assert from 'node:assert/strict';
import { test } from 'node:test';
import { createHash } from 'node:crypto';
import SparkMD5 from 'spark-md5';
import { transferRates, makeLoader, connectSession, readVerified, closeSession } from '../../tools/web/public/flasher/serial-session.js';

const port = { getInfo: () => ({usbVendorId:0x1a86,usbProductId:0x55d3}) };
const terminal = {clean(){},writeLine(){}};
const md5 = data => SparkMD5.ArrayBuffer.hash(data.buffer.slice(data.byteOffset,data.byteOffset+data.byteLength));

test('MD5 known-answer vectors and typed-array slices', () => {
  for (const [input, expected] of [['','d41d8cd98f00b204e9800998ecf8427e'],['abc','900150983cd24fb0d6963f7d28e17f72'],['message digest','f96b697d7cb7938d525a2f31aaf161d0']]) {
    assert.equal(md5(new TextEncoder().encode(input)), expected);
  }
  assert.equal(md5(new TextEncoder().encode('!abc!').subarray(1,4)), '900150983cd24fb0d6963f7d28e17f72');
});

test('fast rates are restricted to the measured chip, USB bridge and stub mode', () => {
  assert.deepEqual(transferRates(port,'ESP32-P4',true),[921600,460800,115200]);
  for (const chip of ['ESP32-C5','ESP32-C6',null]) assert.deepEqual(transferRates(port,chip,true),[115200]);
  assert.deepEqual(transferRates(port,'ESP32-P4',false),[115200]);
  for (const info of [{},{usbVendorId:0x303a,usbProductId:0x1001},{usbVendorId:0x1a86,usbProductId:0x55d4}]) {
    assert.deepEqual(transferRates({getInfo:()=>info},'ESP32-P4',true),[115200]);
  }
});

test('start at the selected ROM baud and assert RTS before releasing reset', async () => {
  class Loader {constructor(options){this.options=options;}}
  const loader=makeLoader(Loader,{},921600,terminal);
  assert.equal(loader.romBaudrate,921600);
  assert.equal(loader.options.baudrate,921600);
  const states=[];
  await loader.options.resetConstructors.hardReset({setRTS:async state=>states.push(state)}).reset();
  assert.deepEqual(states,[true,false]);
});

test('connection fallback resets and closes each failed attempt before retry',async()=>{
  const events=[];
  class Transport {constructor(){events.push('new');}async disconnect(){events.push('close');}}
  class Loader {
    constructor(o){this.rate=o.baudrate;}
    async main(){events.push(this.rate);if(this.rate!==115200)throw Error('link failed');}
    async after(){events.push('reset');}
  }
  const session=await connectSession({Loader,Transport,port,chip:'ESP32-P4',useStub:true,terminal});
  assert.equal(session.baudrate,115200);
  assert.deepEqual(events,['new',921600,'reset','close','new',460800,'reset','close','new',115200]);
  await closeSession(session);
  assert.deepEqual(events.slice(-2),['reset','close']);
});

test('ROM-only sessions stay at 115200 and never upload a stub',async()=>{
  const events=[];
  class Transport {async disconnect(){}}
  class Loader {constructor(){this.chip={postConnect:async()=>events.push('post')};}async detectChip(){events.push('detect');}async main(){throw Error('must not run');}}
  const s=await connectSession({Loader,Transport,port,chip:'ESP32-P4',useStub:false,terminal});
  assert.equal(s.baudrate,115200);assert.deepEqual(events,['detect','post']);
});

function fixture(data, transform=packets=>packets) {
  const digest=new Uint8Array(createHash('md5').update(data).digest());
  const packets=[];for(let i=0;i<data.length;i+=4096)packets.push(data.slice(i,i+4096));packets.push(digest);
  const queue=transform(packets),acks=[];
  const loader={IS_STUB:true,ESP_READ_FLASH:0xd2,FLASH_READ_TIMEOUT:1000,
    checkCommand:async(name,op,payload)=>{
      // Expected bytes from Espressif's READ_FLASH protocol, not our encoder.
      assert.equal(op,0xd2);assert.equal(payload.length,16);
      const v=new DataView(payload.buffer);assert.equal(v.getUint32(0,true),0x30000);
      assert.equal(v.getUint32(4,true),data.length);assert.equal(v.getUint32(8,true),4096);assert.equal(v.getUint32(12,true),64);
    },
    transport:{read:async()=>queue.shift(),write:async bytes=>acks.push(new DataView(bytes.buffer).getUint32(0,true))}};
  return {loader,queue,acks};
}

test('read handles a short final packet and consumes/verifies the MD5 trailer',async()=>{
  const data=Uint8Array.from({length:8197},(_,i)=>(i*73+19)%256);
  const {loader,queue,acks}=fixture(data);
  assert.deepEqual(await readVerified(loader,0x30000,data.length,md5),data);
  assert.deepEqual(acks,[4096,8192,8197]);assert.equal(queue.length,0);
});

test('read rejects truncated packets, bad/missing trailers and modified contents',async()=>{
  const data=new Uint8Array(4096).fill(7);
  for(const transform of [p=>[p[0].subarray(1),p[1]],p=>[p[0],new Uint8Array(16)],p=>[p[0]],p=>[new Uint8Array(4096),p[1]]]) {
    const {loader}=fixture(data,transform);
    await assert.rejects(readVerified(loader,0x30000,data.length,md5));
  }
});

test('read validates ranges and stub support before sending any command',async()=>{
  const loader={IS_STUB:true,checkCommand(){throw Error('must not send');}};
  for(const [address,size] of [[-1,1],[0,0],[0,1.5],[0,33*1024*1024],[0xffffffff,2]]) {
    await assert.rejects(readVerified(loader,address,size,md5),/Invalid flash read range/);
  }
  await assert.rejects(readVerified({...loader,IS_STUB:false},0,1,md5),/require a stub/);
});
