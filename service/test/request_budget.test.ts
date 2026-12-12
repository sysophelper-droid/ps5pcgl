import test from 'node:test';
import assert from 'node:assert/strict';
import {RequestBudget} from '../src/request_budget.ts';
test('maximum snapshot fits authenticated transfer budget; bootstrap remains bounded',()=>{
 const b=new RequestBudget();for(let i=0;i<240;i++)assert.equal(b.take(false,1000),0);
 assert.equal(b.take(false,1000),60000);
 for(let i=0;i<2048;i++)assert.equal(b.take(true,1000),0);
 assert.equal(b.take(true,1000),60000);
 assert.equal(b.take(false,61000),0);assert.equal(b.take(true,61000),0);
});
