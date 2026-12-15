const ready = ChartSDK.create(Uint8Array.from(atob("WASM_BASE64"), c=>c.charCodeAt(0)).buffer);
onmessage = async ({data})=>{
  try {
    const sdk=await ready;
    let hit, failure;
    for (const [operation,...args] of data) {
      if (operation==="pick") {
        hit=sdk.pick(...args);
        if(hit.hits?.length) hit.details=hit.hits.slice(0,64).map(i=>sdk.feature(i));
        continue;
      }
      if (!["open","update","setTime","demo","resize","pan","zoom","fit","style"].includes(operation)) continue;
      try { sdk[operation](...args); } catch(e) { failure=e.message; }
    }
    const info=sdk.info();
    if (hit && data.length===1) return postMessage({hit,info});
    const pixels=sdk.render();
    postMessage({info,pixels,hit,failure},[pixels.buffer]);
  } catch(e) {postMessage({failure:e.message});}
};
