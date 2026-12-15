import { DatabaseSync } from 'node:sqlite';
import { createHash } from 'node:crypto';

// Storage boundary only. Transport MUST authenticate/authorize the caller and
// verify the envelope signature before passing its device identity to append.
// This module holds ciphertext; it is not a pairing server or crypto protocol.
const fields = ['version', 'commandId', 'keyEpoch', 'payloadVersion', 'nonce', 'ciphertext', 'signature'];
function id(value) {
  if (typeof value !== 'string' || !/^[a-zA-Z0-9_-]{1,128}$/.test(value)) throw new Error('Invalid identifier');
  return value;
}
function opaque(value, min, max) {
  if (typeof value !== 'string' || value.length < min || value.length > max || !/^[A-Za-z0-9+/]+={0,2}$/.test(value)) throw new Error('Invalid opaque field');
  const decoded=Buffer.from(value,'base64');
  if (decoded.toString('base64') !== value) throw new Error('Noncanonical base64');
  return value;
}
function encode(envelope) {
  if (!envelope || typeof envelope !== 'object' || Array.isArray(envelope) || Object.keys(envelope).some(k=>!fields.includes(k))) throw new Error('Invalid envelope fields');
  if (envelope.version!==1 || !Number.isSafeInteger(envelope.keyEpoch) || envelope.keyEpoch<1 || !Number.isSafeInteger(envelope.payloadVersion) || envelope.payloadVersion<1) throw new Error('Invalid envelope version');
  id(envelope.commandId);
  opaque(envelope.nonce,16,128);opaque(envelope.ciphertext,24,350000);opaque(envelope.signature,40,256);
  const canonical=JSON.stringify(fields.map(key=>envelope[key]));
  if (Buffer.byteLength(canonical)>256*1024) throw new Error('Envelope too large');
  return {canonical,digest:createHash('sha256').update(canonical).digest('hex')};
}
export class Journal {
  constructor(path) {
    this.db=new DatabaseSync(path);
    this.db.exec(`PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON;
      CREATE TABLE IF NOT EXISTS metadata(version INTEGER NOT NULL);
      INSERT INTO metadata SELECT 1 WHERE NOT EXISTS(SELECT 1 FROM metadata);
      CREATE TABLE IF NOT EXISTS devices(vault TEXT NOT NULL, device TEXT NOT NULL, revoked INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(vault,device));
      CREATE TABLE IF NOT EXISTS operations(vault TEXT NOT NULL, seq INTEGER NOT NULL, device TEXT NOT NULL, command TEXT NOT NULL, digest TEXT NOT NULL, envelope TEXT NOT NULL, PRIMARY KEY(vault,seq), UNIQUE(vault,device,command));`);
    if(this.db.prepare('SELECT version FROM metadata').get().version!==1){this.db.close();throw new Error('Unsupported journal version');}
  }
  // These control-plane functions require an authorized owner; no network API is exposed.
  enroll(vault,device) {this.db.prepare('INSERT INTO devices(vault,device) VALUES(?,?)').run(id(vault),id(device));}
  revoke(vault,device) {this.db.prepare('UPDATE devices SET revoked=1 WHERE vault=? AND device=?').run(id(vault),id(device));}
  authorized(vault,device) {
    const member=this.db.prepare('SELECT revoked FROM devices WHERE vault=? AND device=?').get(id(vault),id(device));
    if(!member || member.revoked) throw new Error('Device not authorized');
  }
  append(vault,authenticatedDevice,envelope) {
    id(vault);id(authenticatedDevice);const {canonical,digest}=encode(envelope);
    this.db.exec('BEGIN IMMEDIATE');
    try {
      this.authorized(vault,authenticatedDevice);
      const previous=this.db.prepare('SELECT seq,digest FROM operations WHERE vault=? AND device=? AND command=?').get(vault,authenticatedDevice,envelope.commandId);
      if(previous){
        if(previous.digest!==digest) throw new Error('Command ID reused with different payload');
        this.db.exec('COMMIT');return {seq:previous.seq,duplicate:true};
      }
      const {seq}=this.db.prepare('SELECT COALESCE(MAX(seq),0)+1 AS seq FROM operations WHERE vault=?').get(vault);
      this.db.prepare('INSERT INTO operations VALUES(?,?,?,?,?,?)').run(vault,seq,authenticatedDevice,envelope.commandId,digest,canonical);
      this.db.exec('COMMIT');return {seq,duplicate:false};
    }catch(error){this.db.exec('ROLLBACK');throw error;}
  }
  replay(vault,authenticatedDevice,after=0,limit=100) {
    this.authorized(vault,authenticatedDevice);
    if(!Number.isSafeInteger(after)||after<0||!Number.isInteger(limit)||limit<1||limit>1000)throw new Error('Invalid replay cursor/limit');
    return this.db.prepare('SELECT seq,device,envelope FROM operations WHERE vault=? AND seq>? ORDER BY seq LIMIT ?').all(vault,after,limit).map(r=>({seq:r.seq,deviceId:r.device,envelope:Object.fromEntries(JSON.parse(r.envelope).map((value,index)=>[fields[index],value]))}));
  }
  close(){this.db.close();}
}
