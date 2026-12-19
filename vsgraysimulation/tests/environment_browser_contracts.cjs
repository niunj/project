// No HTTP route is assumed. Exercise the shared browser codec with a real C++ reply.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {createRequire} = require('node:module');

module.exports = async function run(repo, fixturePath) {
  const local = createRequire(path.join(repo, 'web/sim-console/package.json'));
  const ts = local('typescript');
  const source = path.join(repo, 'web/sim-console/src/environment-control.ts');
  const program = ts.createProgram([source], {strict:true, noEmit:true,
    target:ts.ScriptTarget.ES2022, module:ts.ModuleKind.ESNext,
    lib:['lib.es2022.d.ts','lib.dom.d.ts'], skipLibCheck:true});
  const errors = ts.getPreEmitDiagnostics(program);
  assert.equal(errors.length, 0, errors.map(d=>ts.flattenDiagnosticMessageText(d.messageText,'\n')).join('\n'));
  const compiled = ts.transpileModule(fs.readFileSync(source,'utf8'),
    {compilerOptions:{target:ts.ScriptTarget.ES2022,module:ts.ModuleKind.CommonJS}});
  const api={};new Function('exports',compiled.outputText)(api);
  const fixture=JSON.parse(fs.readFileSync(fixturePath,'utf8'));
  const transport=async()=>structuredClone(fixture.reply);
  const response=await api.sendEnvironment(transport,fixture.request);
  assert.equal(response.status,'applied');
  assert.equal(response.state.schema,'vsgraysim.environment.state');
  const state={...response.state,revision:'9007199254740993'};
  const patch={utc_origin:{hours_utc:13}};
  const edit=api.environmentEdit(state,patch,'browser-retry');
  assert.equal(edit.expected_revision,'9007199254740993');
  patch.utc_origin.hours_utc=21;
  assert.equal(edit.patch.utc_origin.hours_utc,13);
  const read=api.environmentRead(state.scene_id,state.instance_id,'read');
  assert.equal(read.operation,'read');
  assert.equal(Object.hasOwn(read,'patch'),false);
  await assert.rejects(()=>api.sendEnvironment(async()=>({...fixture.reply,request_id:'wrong'}),fixture.request));
  await assert.rejects(()=>api.sendEnvironment(async()=>({...fixture.reply,status:'unknown'}),fixture.request));
  await assert.rejects(()=>api.sendEnvironment(async()=>({...fixture.reply,state:{...fixture.reply.state,instance_id:'other'}}),fixture.request));
  await assert.rejects(()=>api.sendEnvironment(async()=>({...fixture.reply,state:{...fixture.reply.state,revision:9007199254740993}}),fixture.request));
  const unknown={schema:'vsgraysim.environment.reply',version:1,request_id:fixture.request.request_id,
    status:'indeterminate',error:{code:'commit_outcome_unknown',message:'refresh'}};
  assert.equal((await api.sendEnvironment(async()=>unknown,fixture.request)).status,'indeterminate');
  return {typescript:ts.version,status:'passed',checks:12};
};
if(require.main===module)module.exports(path.resolve(__dirname,'..'),process.argv[2]).then(console.log).catch(e=>{console.error(e);process.exitCode=1;});
