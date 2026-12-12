/* One maximum-size 20,000-app snapshot needs 625 page requests. Keep the
 * bootstrap budget separate so successful authenticated transfers fit without
 * allowing a larger anonymous pairing/authentication budget. Bounded arrays. */
export class RequestBudget {
 private bootstrap:number[]=[];private transfer:number[]=[];
 take(authorizedTransfer:boolean,now=Date.now()):number {
  const limit=authorizedTransfer?2048:240;
  const hits=(authorizedTransfer?this.transfer:this.bootstrap).filter(t=>t>now-60000);
  const wait=hits.length>=limit?Math.max(1000,hits[0]+60000-now):0;
  if(!wait)hits.push(now);
  if(authorizedTransfer)this.transfer=hits;else this.bootstrap=hits;
  return wait;
 }
}
