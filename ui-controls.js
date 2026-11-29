'use strict';
(function(){
 const paths={minus:'M2 8h12',maximize:'M2 2h12v12H2z',restore:'M5 2h9v9M2 5h9v9H2z',close:'M2 2l12 12M14 2L2 14',chevron:'M4 6l4 4 4-4',left:'M10 3L5 8l5 5',right:'M6 3l5 5-5 5',overview:'M2 2h5v5H2zM9 2h5v5H9zM2 9h5v5H2zM9 9h5v5H9z',display:'M2 3h12v8H2zM5 14h6M8 11v3',layout:'M2 2h12v12H2zM6 2v12M10 2v12',wheel:'M8 1a7 7 0 100 14A7 7 0 008 1zM1 7h14M8 7v8',connect:'M6 2v4M10 2v4M4 6h8v3a4 4 0 01-8 0zM8 13v2',undo:'M6 3L2 7l4 4M2 7h7a5 5 0 015 5',redo:'M10 3l4 4-4 4M14 7H7a5 5 0 00-5 5',more:'M3 8h.1M8 8h.1M13 8h.1',eye:'M1 8s3-5 7-5 7 5 7 5-3 5-7 5-7-5-7-5zM8 6a2 2 0 100 4 2 2 0 000-4',lock:'M4 7V5a4 4 0 018 0v2M3 7h10v8H3z',unlock:'M5 7V5a3 3 0 016 0M3 7h10v8H3z',check:'M2 8l4 4L14 3',download:'M8 1v9M4 6l4 4 4-4M2 12v3h12v-3',info:'M8 7v5M8 3h.1M8 1a7 7 0 100 14A7 7 0 008 1z'};
 function icon(name){return '<svg class="lx-icon'+(name==='chevron'?' lx-chevron':'')+'" viewBox="0 0 16 16" aria-hidden="true"><path d="'+(paths[name]||paths.info)+'" stroke-linecap="round" stroke-linejoin="round" vector-effect="non-scaling-stroke"/></svg>';}
 // C32 also renders on a host progressbar when the browser control is not used.
 function setProgress(node, value, max = 100) {
  const known = Number.isFinite(value) && Number.isFinite(max) && max > 0;
  node.classList.toggle('is-indeterminate', !known);
  if (known) {
   const bounded = Math.max(0, Math.min(max, value));
   node.setAttribute('aria-valuemin', '0');
   node.setAttribute('aria-valuemax', String(max));
   node.setAttribute('aria-valuenow', String(bounded));
   node.style.setProperty('--sro-progress', (100 * bounded / max) + '%');
  } else {
   for (const attribute of ['aria-valuemin', 'aria-valuemax', 'aria-valuenow']) node.removeAttribute(attribute);
   node.style.removeProperty('--sro-progress');
  }
 }
 window.UIControls = {icon, setProgress};
})();
