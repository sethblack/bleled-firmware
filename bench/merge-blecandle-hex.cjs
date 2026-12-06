const fs = require("node:fs");
const path = require("node:path");
const [softDevice, application, destination] = process.argv.slice(2);
if (!softDevice || !application || !destination) {
  throw new Error("Usage: node merge-blecandle-hex.cjs s130_nrf51_2.0.1_softdevice.hex candle-a.hex candle-a-with-s130.hex");
}

function read(file, minimum, maximum) {
  const result = new Map();
  let base = 0, ended = false;
  for (const line of fs.readFileSync(file,"utf8").trim().split(/\r?\n/)) {
    if (ended || !/^:(?:[0-9a-f]{2})+$/i.test(line)) throw new Error("Malformed Intel HEX record in " + file);
    const bytes = Buffer.from(line.slice(1),"hex");
    if (bytes.length !== bytes[0]+5 || (bytes.reduce((sum,b) => sum+b,0)&255)) {
      throw new Error("Invalid record size or checksum in " + file);
    }
    const offset = bytes.readUInt16BE(1);
    switch (bytes[3]) {
      case 0:
        for (let i = 0; i < bytes[0]; i += 1) {
          const address = base + offset + i;
          if (address < minimum || address >= maximum || result.has(address)) {
            throw new Error("Unexpected or repeated address 0x" + address.toString(16) + " in " + file);
          }
          result.set(address, bytes[4+i]);
        }
        break;
      case 1: ended = true; break;
      case 2: base = bytes.readUInt16BE(4) * 16; break;
      case 4: base = bytes.readUInt16BE(4) * 65536; break;
      case 3: case 5: break;
      default: throw new Error("Unsupported Intel HEX record in " + file);
    }
  }
  if (!ended || !result.has(minimum)) throw new Error("Missing EOF or vector address in " + file);
  return result;
}

function line(type, offset, values) {
  const data = [values.length,offset>>8,offset&255,type,...values];
  data.push((-data.reduce((sum,b)=>sum+b,0))&255);
  return ":" + Buffer.from(data).toString("hex").toUpperCase();
}
if (!path.basename(softDevice).match(/^s130_nrf51_2\.0\.1_softdevice\.hex$/i)) throw new Error("Use Nordic S130 2.0.1.");
const vendor = read(softDevice,0,0x1b000);
const app = read(application,0x1b000,0x40000);
const stack = app.get(0x1b000) + app.get(0x1b001)*256 + app.get(0x1b002)*65536 + app.get(0x1b003)*16777216;
if (stack !== 0x20004000) throw new Error("Application does not target the expected 16 KiB RAM layout.");
const all = new Map([...vendor,...app]);
const out = [];
let bank = -1, offset = 0, values = [];
function flush() {
  if (values.length) { out.push(line(0,offset,values)); values = []; }
}
for (const address of [...all.keys()].sort((a,b)=>a-b)) {
  const nextBank = address >>> 16, nextOffset = address & 65535;
  if (nextBank !== bank) {
    flush();
    bank = nextBank;
    out.push(line(4,0,[bank>>>8,bank&255]));
  }
  if (nextOffset !== offset + values.length || values.length === 16) flush();
  if (!values.length) offset = nextOffset;
  values.push(all.get(address));
}
flush();
out.push(line(1,0,[]));
fs.writeFileSync(destination,out.join("\n")+"\n",{flag:"wx"});
console.log("Verified address ranges and combined",vendor.size,"SoftDevice bytes with",app.size,"application bytes.");
