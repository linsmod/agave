var tag = (typeof __gateTag === 'undefined') ? 'undefined' : String(__gateTag);
postMessage('worker:' + tag);