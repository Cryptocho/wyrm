(() => {
  'use strict';
  const payload = JSON.parse(document.getElementById('report-data').textContent);
  const app = document.getElementById('app');
  const state = {camera: 'hero', variant: {A: 'final', B: 'final', C: 'final'}, fit: true, factor: 1, panX: 0, panY: 0, diff: false, dragging: false};
  const stages = ['A', 'B', 'C'];
  const byKey = new Map(payload.cameras.map((camera) => [camera.key, camera]));
  const el = (tag, cls, text) => { const node = document.createElement(tag); if (cls) node.className = cls; if (text !== undefined && text !== null) node.textContent = String(text); return node; };
  const link = (href, label, cls = '') => { const a = el('a', cls, label); a.href = href; a.target = '_blank'; a.rel = 'noopener'; return a; };
  const statusClass = (value) => `status status-${String(value || 'not_run').replace(/[^a-z0-9_-]/gi, '').toLowerCase()}`;
  const fmt = (value, suffix = '') => value === null || value === undefined || value === '' ? '未采集' : `${value}${suffix}`;
  function addHeader() {
    const header = el('header', 'masthead');
    const brand = el('div', 'brand');
    brand.append(el('div', 'brand-mark', 'SA'), el('div', 'brand-copy'));
    brand.lastChild.append(el('div', 'eyebrow', 'WYRM · SUN ARCHIVE'), el('h1', '', '视觉证据工作台'), el('p', 'subtitle', '离线 A / B / C 对照 · 原图可溯源 · 不修改正式截图'));
    header.append(brand);
    const meta = el('div', 'header-meta');
    meta.append(el('span', statusClass(payload.overall_status), ({passed:'证据完整',partial:'部分证据',failed:'检查失败'})[payload.overall_status] || payload.overall_status));
    meta.append(link('results.json', '查看完整 results.json', 'text-link'));
    meta.append(el('small', '', `生成于 ${payload.generated_at || '未知'}`));
    header.append(meta);
    app.append(header);
    if (payload.preview_note) { const note = el('div', 'alert alert-warn'); note.append(el('strong', '', '隔离 UI 预览'), el('span', '', payload.preview_note)); app.append(note); }
    if (payload.input_errors?.length) {
      const alert = el('div', 'alert alert-error'); alert.append(el('strong', '', '输入或一致性检查失败'));
      const ul = el('ul'); payload.input_errors.forEach((error) => ul.append(el('li', '', error))); alert.append(ul); app.append(alert);
    } else if (payload.overall_status === 'partial') {
      const alert = el('div', 'alert alert-warn'); alert.append(el('strong', '', '报告有效，但仍有未运行或未提供的评估项。'));
      alert.append(el('span', '', '未运行不代表通过；请查看验证与审美评估区。')); app.append(alert);
    }
  }
  function cameraNav() {
    const section = el('section', 'camera-nav');
    section.append(el('div', 'section-kicker', '01 / 取景'));
    const row = el('div', 'camera-tabs');
    const groups = [
      ['hero','主机位'], ['detail','细节'], ['ground','地面'], ['reverse','反向'], ['hero-2560','主机位 · 2560'],
      ...['path-000','path-120','path-240','path-360','path-479'].map((key) => [key, `路径 · ${key.slice(-3)}`])
    ];
    groups.forEach(([key, label]) => {
      if (!byKey.has(key)) return;
      const button = el('button', `camera-tab${state.camera === key ? ' active' : ''}`, label); button.type = 'button';
      button.addEventListener('click', () => { state.camera = key; state.variant = {A:'final',B:'final',C:'final'}; render(); }); row.append(button);
    });
    section.append(row);
    const note = el('p', 'muted', '滚轮缩放 · 拖拽平移 · 三列视口同步 · 原尺寸为 1:1 像素显示'); section.append(note);
    return section;
  }
  function choices(camera, stage) {
    const item = byKey.get(camera); return item?.stages?.[stage] || [];
  }
  function findVariant(camera, stage, requested) {
    const list = choices(camera, stage); return list.find((entry) => entry.variant === requested) || list.find((entry) => entry.variant === 'final') || list[0] || null;
  }
  function variantLabel(variant) {
    if (variant === 'final') return '最终颜色';
    if (variant.startsWith('debug:')) return `调试 · ${variant.slice(6)}`;
    if (variant.startsWith('effect:')) { const name = variant.slice(7); return name.endsWith('-on') ? `效果开启实验 · ${name.slice(0,-3)}` : `关闭效果 · ${name.replace(/-off$/, '')}`; }
    return variant;
  }
  function renderImageCard(stage, capture) {
    const card = el('article', `image-card stage-${stage.toLowerCase()}`);
    const heading = el('div', 'image-heading');
    const name = el('div', 'stage-title'); name.append(el('span', 'stage-letter', stage), el('span', 'stage-name', ({A:'First Light',B:'Renderer',C:'Assets'})[stage])); heading.append(name);
    if (capture) heading.append(link(capture.image_url, '打开原始 PNG ↗', 'image-link'));
    card.append(heading);
    const caprow = el('div', 'image-meta');
    caprow.append(el('span', '', capture ? `${capture.width} × ${capture.height} · frame ${capture.frame}` : '所需证据缺失'));
    caprow.append(el('span', '', capture ? variantLabel(capture.variant) : ''));
    card.append(caprow);
    const frame = el('div', 'image-frame'); frame.dataset.stage = stage;
    if (capture) {
      const img = el('img', 'capture-image'); img.src = capture.image_url; img.alt = `${stage} ${capture.id}`; img.draggable = false;
      img.addEventListener('load', updateViewport); img.addEventListener('error', () => frame.append(el('span','image-error','无法离线读取图片'))); frame.append(img);
    } else frame.append(el('span', 'image-error', '没有该变体的有效图像'));
    frame.addEventListener('pointerdown', (event) => {
      if (event.button !== 0) return; state.dragging = true; state.lastX = event.clientX; state.lastY = event.clientY; frame.setPointerCapture(event.pointerId); frame.classList.add('dragging');
    });
    frame.addEventListener('pointermove', (event) => { if (!state.dragging) return; state.panX += event.clientX - state.lastX; state.panY += event.clientY - state.lastY; state.lastX = event.clientX; state.lastY = event.clientY; updateViewport(); });
    frame.addEventListener('pointerup', () => { state.dragging = false; frame.classList.remove('dragging'); });
    frame.addEventListener('pointercancel', () => { state.dragging = false; frame.classList.remove('dragging'); });
    frame.addEventListener('wheel', (event) => { event.preventDefault(); state.factor = Math.min(10, Math.max(0.12, state.factor * (event.deltaY < 0 ? 1.12 : 0.89))); updateViewport(); }, {passive:false});
    card.append(frame);
    const selector = el('div', 'variant-row');
    const select = el('select', 'variant-select'); select.setAttribute('aria-label', `${stage} 证据变体`);
    choices(state.camera, stage).forEach((item) => { const option = el('option', '', variantLabel(item.variant)); option.value = item.variant; select.append(option); });
    const active = capture?.variant || 'final'; select.value = active;
    select.disabled = choices(state.camera, stage).length < 2;
    select.addEventListener('change', () => { state.variant[stage] = select.value; render(); }); selector.append(select);
    if (capture?.metadata_url) selector.append(link(capture.metadata_url, '元数据 JSON', 'small-link'));
    if (capture?.native_raw_metadata_url) selector.append(link(capture.native_raw_metadata_url, '原始 native sidecar', 'small-link'));
    if (capture?.log_url) selector.append(link(capture.log_url, '运行日志', 'small-link'));
    card.append(selector);
    return card;
  }
  function viewportControls() {
    const controls = el('div', 'viewport-controls');
    const fit = el('button', `tool-button${state.fit ? ' active' : ''}`, '适合视口'); fit.type='button'; fit.onclick=()=>{state.fit=true;state.factor=1;state.panX=0;state.panY=0;updateViewport();}; controls.append(fit);
    const actual = el('button', `tool-button${!state.fit && state.factor === 1 ? ' active' : ''}`, '原尺寸 1:1'); actual.type='button'; actual.onclick=()=>{state.fit=false;state.factor=1;state.panX=0;state.panY=0;updateViewport();}; controls.append(actual);
    const down = el('button', 'tool-button icon-button', '−'); down.type='button'; down.onclick=()=>{state.factor=Math.max(.12,state.factor/1.2);updateViewport();}; controls.append(down);
    const range = el('input','zoom-range'); range.type='range'; range.min='.12'; range.max='10'; range.step='.04'; range.value=String(state.factor); range.setAttribute('aria-label','缩放比例'); range.oninput=()=>{state.factor=Number(range.value);updateViewport();}; controls.append(range);
    const up = el('button', 'tool-button icon-button', '+'); up.type='button'; up.onclick=()=>{state.factor=Math.min(10,state.factor*1.2);updateViewport();}; controls.append(up);
    const reset = el('button','tool-button','重置平移'); reset.type='button'; reset.onclick=()=>{state.panX=0;state.panY=0;updateViewport();}; controls.append(reset);
    return controls;
  }
  function updateViewport() {
    document.querySelectorAll('.image-frame').forEach((frame) => {
      const img = frame.querySelector('img'); if (!img || !img.naturalWidth) return;
      const bounds = frame.getBoundingClientRect(); const base = state.fit ? Math.min(bounds.width/img.naturalWidth,bounds.height/img.naturalHeight) : 1;
      const scale = base * state.factor; const x = (bounds.width-img.naturalWidth*scale)/2 + state.panX; const y = (bounds.height-img.naturalHeight*scale)/2 + state.panY;
      img.style.transform = `translate(${x}px,${y}px) scale(${scale})`;
    });
    const label = document.getElementById('zoom-label'); if (label) label.textContent = `${state.fit ? '适配' : '原始'} · ${Math.round(state.factor*100)}%`;
    const range = document.querySelector('.zoom-range'); if (range) range.value = String(state.factor);
  }
  function imageSection() {
    const section = el('section', 'comparison-section');
    const top = el('div','section-heading'); top.append(el('div','section-kicker','02 / 逐像素比较'), el('h2','','原始画面 · 同步缩放与平移'), el('p','muted','原始 PNG 只读展示。选择单项效果关闭或调试视图，快速观察其对画面的影响。')); section.append(top);
    app.append(cameraNav());
    const toolbar = viewportControls(); const zoomLabel = el('span','zoom-label','适配 · 100%'); zoomLabel.id='zoom-label'; toolbar.append(zoomLabel);
    const diffToggle = el('button', `tool-button diff-toggle${state.diff?' active':''}`, state.diff?'隐藏 B / C 差异':'查看 B / C 差异'); diffToggle.type='button'; diffToggle.onclick=()=>{state.diff=!state.diff;render();}; toolbar.append(diffToggle); section.append(toolbar);
    const grid = el('div','image-grid');
    const selected = {};
    stages.forEach((stage) => { selected[stage] = findVariant(state.camera,stage,state.variant[stage]); if (selected[stage]) state.variant[stage]=selected[stage].variant; grid.append(renderImageCard(stage,selected[stage])); });
    section.append(grid);
    if (state.diff) section.append(diffSection(state.camera, selected.B, selected.C));
    app.append(section); requestAnimationFrame(updateViewport);
  }

  function motionSection() {
    const items = payload.motion || [];
    const section = el('section', 'motion-section');
    section.append(el('div', 'section-kicker', '03 / 镜头运动'), el('h2', '', '路径视频 · 480 帧 / 60 Hz'),
      el('p', 'muted', '直接播放编码视频；同时链接原始复核、联系表、五个指定帧与 ffprobe 元数据。失败状态如实显示，不由视频存在推断捕获通过。'));
    const grid = el('div', 'motion-grid');
    items.forEach((item) => {
      const card = el('article', `motion-card stage-${String(item.stage || '').toLowerCase()}`);
      const title = el('div', 'motion-card-heading');
      title.append(el('div', 'stage-title', `${item.stage || '—'} · ${({A:'First Light',B:'Renderer',C:'Assets'})[item.stage] || ''}`));
      title.append(el('span', statusClass(item.receipt_status), item.receipt_status || '无捕获回执'));
      card.append(title);
      if (item.video_url) {
        const video = el('video', 'motion-video');
        video.controls = true; video.preload = 'metadata'; video.src = item.video_url;
        video.setAttribute('aria-label', `${item.stage} camera path motion video`);
        if (item.contact_sheet_url) video.poster = item.contact_sheet_url;
        card.append(video);
        card.append(link(item.video_url, `打开 / 下载视频 · ${item.video_kind || 'motion'}`, 'small-link'));
      } else card.append(el('p', 'empty-state', '此阶段尚无可播放视频。'));
      if (item.receipt_commit) card.append(el('small', 'motion-identity', `回执 Git commit：${item.receipt_commit}`));
      if (item.receipt_error) card.append(el('p', 'motion-error', `回执错误：${item.receipt_error}`));
      const links = el('div', 'motion-links');
      [[item.receipt_url,'capture.json'],[item.ffprobe_url,'ffprobe JSON'],[item.review_index_url,'复核页面'],
        [item.review_url,'复核 JSON'],[item.contact_sheet_url,'联系表'],[item.fine_line_closeups_url,'细线近景']]
        .forEach(([url,label]) => { if (url) links.append(link(url, label, 'small-link')); });
      (item.frames || []).forEach((frame) => links.append(link(frame.url, `帧 ${frame.frame}`, 'small-link')));
      if (links.childNodes.length) card.append(links);
      grid.append(card);
    });
    if (!items.length) grid.append(el('p', 'empty-state', '没有运动证据记录。'));
    section.append(grid); app.append(section);
  }

  function identitySection() {
    const rows = payload.identities || [];
    if (!rows.length) return;
    app.append(el('p', 'muted', 'capture 渲染器与 benchmark 桌面程序是不同构建目标；各自 SHA 单独记录，不能互相替代。'));
    app.append(table('阶段构建身份 · baseline 与 source/build 分离', rows, [
      {label:'阶段',get:r=>r.stage},
      {label:'baseline commit',get:r=>r.baseline_commit},
      {label:'source commit',get:r=>r.source_commit},
      {label:'编译 source commit',get:r=>r.build_source_commit},
      {label:'capture 可执行 SHA-256',get:r=>r.executable_sha256},
      {label:'benchmark source commit',get:r=>r.benchmark_source_commit},
      {label:'benchmark 可执行 SHA-256',get:r=>r.benchmark_executable_sha256},
      {label:'benchmark shader SHA-256',get:r=>r.benchmark_shader_sha256},
      {label:'C 资产树 SHA-256',get:r=>r.asset_tree_sha256},
      {label:'manifest',get:r=>r.manifest_url,link:true,linkLabel:'打开 manifest ↗'},
    ], '未记录阶段构建身份。'));
  }

  function assetSection() {
    const rows = payload.assets?.C || [];
    if (!rows.length) return;
    app.append(table('C · 已加载场景资产身份', rows, [
      {label:'组件',get:r=>r.component},
      {label:'GLB 文件',get:r=>r.path_url,link:true,linkLabel:'打开 GLB ↗'},
      {label:'资产元数据',get:r=>r.metadata_url,link:true,linkLabel:'打开 JSON ↗'},
      {label:'统计',get:r=>Object.entries(r.stats||{}).map(([k,v])=>`${k} ${v}`).join(' · ')},
      {label:'GLB SHA-256',get:r=>r.sha256},
      {label:'JSON SHA-256',get:r=>r.metadata_sha256},
    ], '正式 C 资产身份缺失。'));
  }

  function diffSection(cameraKey, b, c) {
    const section=el('div','diff-panel'); section.append(el('div','section-kicker','B → C / 差异诊断'),el('h3','','像素差异与元数据差异'));
    const item=(payload.diffs||[]).find((entry)=>entry.camera_key===cameraKey && entry.variant===(b?.variant||'final') && entry.variant===(c?.variant||'final'));
    if (!item) { section.append(el('p','muted','当前选择没有同分辨率的 B/C 对照差异图。')); return section; }
    const row=el('div','diff-layout'); const preview=el('div','diff-preview'); const img=el('img','diff-image'); img.src=item.image_url; img.alt='B/C 绝对像素差异热图'; img.draggable=false; preview.append(img,el('span','diff-caption','绝对通道差异 · 对比度增强仅用于可视化')); row.append(preview);
    const stats=el('div','diff-stats');
    [['不同像素',fmt(item.metrics.changed_pixels)],['不同像素占比',fmt(item.metrics.changed_fraction!==undefined?(item.metrics.changed_fraction*100).toFixed(3):null,'%')],['平均绝对误差 RGB',fmt(item.metrics.mean_absolute_error_rgb?.map((v)=>Number(v).toFixed(3)).join(' / '))],['Alpha 平均绝对误差',fmt(item.metrics.alpha_mean_absolute_error)],['峰值通道差',fmt(item.metrics.max_channel_error)],['图像尺寸',`${item.width} × ${item.height}`]].forEach(([name,value])=>{const box=el('div','stat-box');box.append(el('span','stat-label',name),el('strong','',value));stats.append(box);});
    if(item.metadata_differences?.length){const sub=el('div','metadata-diff');sub.append(el('h4','','B / C 原生元数据差异（不含 live materials）'));const ul=el('ul');item.metadata_differences.forEach((d)=>ul.append(el('li','',`${d.path}: ${JSON.stringify(d.left)} → ${JSON.stringify(d.right)}`)));sub.append(ul);stats.append(sub);} else stats.append(el('p','status status-passed','未发现 live materials 以外的原生元数据差异'));
    if(item.live_scene_material_differences?.length){const sub=el('div','metadata-diff');sub.append(el('h4','','B / C 实际材质差异（信息项；不阻断）'));const ul=el('ul');item.live_scene_material_differences.forEach((d)=>ul.append(el('li','',`${d.path}: ${JSON.stringify(d.left)} → ${JSON.stringify(d.right)}`)));sub.append(ul);stats.append(sub);}
    row.append(stats);section.append(row);return section;
  }
  function table(title, rows, columns, emptyText='没有记录') {
    const section=el('section','data-section');section.append(el('div','section-heading'),el('div','section-kicker','证据记录'),el('h2','',title));
    if(!rows?.length){section.append(el('p','empty-state',emptyText));return section;}
    const wrap=el('div','table-wrap'), t=el('table','data-table'),thead=el('thead'),tr=el('tr');columns.forEach((column)=>tr.append(el('th','',column.label)));thead.append(tr);t.append(thead);const body=el('tbody');
    rows.forEach((row)=>{const line=el('tr');columns.forEach((column)=>{const cell=el('td');let value=column.get(row);if(column.status){cell.append(el('span',statusClass(value),value||'not_run'));}else if(column.link&&value){cell.append(link(value,column.linkLabel||'打开 ↗','small-link'));}else if(value instanceof Node){cell.append(value);}else cell.textContent=value===null||value===undefined?'—':String(value);line.append(cell);});body.append(line);});t.append(body);wrap.append(t);section.append(wrap);return section;
  }
  function performanceSection() {
    const section=el('section','performance-section');section.append(el('div','section-kicker','03 / 性能证据'),el('h2','','性能与资源 · 独立呈现'),el('p','muted','桌面硬件计时与视觉判断分开。下表仅列出 benchmark.json 实测值；空值表示未测，不以 0 代替。'));
    const runtime=el('div','device-strip');
    (payload.benchmarks||[]).forEach((stage)=>{const chip=el('div','runtime-chip'),cap=stage.capture_equipment||{},val=cap.validation||{},icd=cap.icd||{},vk=cap.vulkan||{};chip.append(el('strong','',stage.stage),el('span','',`${stage.device?.gpu||'GPU 未知'} · ${stage.device?.driver||'驱动未知'} · ${stage.device?.api||'API 未知'}`));const vs=stage.vsync||{};chip.append(el('small','',`VSync ${vs.enabled===true?'开':vs.enabled===false?'关':'未记录'} · ${vs.present_mode||'Present 未记录'} · 呈现等待 ${vs.wait_included===true?'计入':vs.wait_included===false?'未计入':'未知'}`));chip.append(el('small','',stage.device?.timestamp_queries===true?'GPU 时间戳可用':`GPU 时间戳未用 / 不可用 · ${stage.device?.timestamp_query_reason||'未提供能力原因'}`),el('small','',stage.device?.memory_stats===true?'显存统计可用':`显存统计未追踪 · ${stage.device?.memory_stats_reason||'未提供能力原因'}`));chip.append(el('small','',`Presenter blit GPU timestamps ${stage.device?.present_blit_timestamp_queries===true?'available':stage.device?.present_blit_timestamp_queries===false?'unavailable':'unknown'} · read misses ${stage.device?.present_blit_query_read_misses??'unknown'}`));chip.append(el('small','',`ICD ${icd.path||'未记录'} ${icd.sha256?`(${icd.sha256.slice(0,12)})`:''} · ${cap.window_backend||'窗口后端未知'} · Validation ${val.enabled===true?'on':val.enabled===false?'off':'未知'} / layer ${val.layer_enabled===true?'on':val.layer_enabled===false?'off':'未知'}`));chip.append(el('small','',`Toolchain ${stage.capture_toolchain?JSON.stringify(stage.capture_toolchain):'未记录'} · Vulkan ${vk.summary?JSON.stringify(vk.summary):'未记录'}`));runtime.append(chip);});section.append(runtime);
    const rows=[]; (payload.benchmarks||[]).forEach((stage)=>{(stage.runs||[]).forEach((run)=>rows.push({stage:stage.stage,width:run.width,height:run.height,rounds:run.rounds??'—',effects:run.effects_label||'默认效果',warmup:run.warmup_frames,samples:run.sample_frames,cpu:run.cpu_frame_ms,gpu:run.gpu_frame_ms,gpuReason:run.gpu_unavailable_reason||stage.device?.timestamp_query_reason,gpuStages:run.gpu_stages_ms,gpuPasses:run.gpu_passes_ms,gpuPassUnavailable:stage.device?.timestamp_query_reason,presentBlit:run._present_blit_distribution,presentBlitReason:run.gpu_present_blit_unavailable_reason||run.gpu_present_blit_reason,waitParts:run._wait_distributions,callCounters:run._call_counters,draw:run.draw_calls,drawTotal:run.draw_calls_total,tri:run.triangles,triTotal:run.triangles_total,sub:run.submissions,subTotal:run.submissions_total,wait:run.waits,waitTotal:run.waits_total,memory:run.peak_memory_bytes,memoryReason:run.memory_unavailable_reason||run.memory_metric,vsync:run.vsync,raw:run._raw_run_urls||[],rawLogs:run._raw_log_urls||[],samplesFile:run._samples_url}));});
    const ms=(d)=> d&&typeof d==='object'?`P50 ${fmt(d.p50,' ms')} · P95 ${fmt(d.p95,' ms')} · P99 ${fmt(d.p99,' ms')}`:fmt(d,' ms');
    const gpuStages=(d)=>d&&typeof d==='object'?Object.entries(d).map(([k,v])=>`${k}: ${v?.p50===undefined?'未测':Number(v.p50).toFixed(3)+' ms'}`).join(' · '):'未提供';
    const rawLinks=(urls,samplesFile,logs)=>{const box=el('div','raw-links');if(samplesFile)box.append(link(samplesFile,'合并样本 ↗','small-link'));urls.forEach((url,index)=>box.append(link(url,`轮 ${index+1} ↗`,'small-link')));(logs||[]).forEach((entry,index)=>{const url=typeof entry==='string'?entry:entry?.url;if(!url)return;const label=typeof entry==='string'?`日志 ${index+1} ↗`:`${entry?.label||`日志 ${index+1}`} ↗`;const anchor=link(url,label,'small-link');if(entry&&typeof entry==='object'&&entry.sha256)anchor.title=`SHA-256 ${entry.sha256}`;box.append(anchor);});return box;};
    const vsyncLabel=(v)=>`${v?.enabled===true?'开':v?.enabled===false?'关':'—'} · ${v?.present_mode||'—'} · wait ${v?.wait_included===true?'in':v?.wait_included===false?'out':'?'}`;
    const waitParts=(d)=>d?`submit ${d.cpu_submit_ms?.p50?.toFixed(3)??'—'} · render-wait ${d.render_wait_ms?.p50?.toFixed(3)??'—'} · present-wait ${d.present_wait_ms?.p50?.toFixed(3)??'—'} · other ${d.other_wait_ms?.p50?.toFixed(3)??'—'} · acquire ${d.acquire_ms?.p50?.toFixed(3)??'—'} · present-call ${d.present_call_ms?.p50?.toFixed(3)??'—'} · GPU render-span ${d.gpu_render_span_ms?.p50?.toFixed(3)??'—'} ms`:'未提供';
    const callCounts=(d)=>d?`acquire ${d.acquire_calls?.median??'—'} / ${d.acquire_calls?.total??'—'} · present ${d.present_call_calls?.median??'—'} / ${d.present_call_calls?.total??'—'}`:'未提供';
    const presentBlitLabel=(d,reason)=>d&&typeof d==='object'?ms(d):`未测 · ${reason||'原因未记录'}`;
    const cols=[{label:'阶段',get:r=>r.stage},{label:'分辨率',get:r=>`${r.width}×${r.height}`},{label:'轮数',get:r=>r.rounds},{label:'运行',get:r=>r.effects},{label:'预热 / 样本（每轮）',get:r=>`${r.warmup??'—'} / ${r.samples??'—'}`},{label:'CPU 帧时',get:r=>ms(r.cpu)},{label:'GPU 阶段帧时',get:r=>r.gpu===null||r.gpu===undefined?`未采集 · ${r.gpuReason||'原因未记录'}`:ms(r.gpu)},{label:'GPU 传统滚动桶 P50',get:r=>gpuStages(r.gpuStages)},{label:'GPU graph passes P50',get:r=>r.gpuPasses?gpuStages(r.gpuPasses):r.stage==='A'?'A 基线未提供 graph pass 计时':`未采集 · ${r.gpuPassUnavailable||'设备原因未记录'}`},{label:'GPU Presenter blit（独立，不计入 renderer）',get:r=>presentBlitLabel(r.presentBlit,r.presentBlitReason)},{label:'调用与明确等待 / render span P50（ms）',get:r=>waitParts(r.waitParts)},{label:'Acquire / Present 调用次数每帧中位数 · 总计',get:r=>callCounts(r.callCounters)},{label:'Draw / Triangles 每帧 · 总计',get:r=>`${r.draw??'—'} · ${r.drawTotal??'—'} / ${r.tri??'—'} · ${r.triTotal??'—'}`},{label:'提交 / 明确等待 每帧 · 总计',get:r=>`${r.sub??'—'} · ${r.subTotal??'—'} / ${r.wait??'—'} · ${r.waitTotal??'—'}`},{label:'峰值内存',get:r=>r.memory===null||r.memory===undefined?`未追踪 · ${r.memoryReason||'原因未记录'}`:`${(r.memory/1048576).toFixed(1)} MiB`},{label:'VSync / Present',get:r=>vsyncLabel(r.vsync)},{label:'原始三轮',get:r=>rawLinks(r.raw,r.samplesFile,r.rawLogs)}];
    section.append(table('硬件帧时间与资源',rows,cols,'没有性能采样。'));
    if(payload.performance_insights?.b_effect_cost?.length)section.append(table('B：新增效果组合成本（全效果 − 全部关闭）',payload.performance_insights.b_effect_cost,[{label:'分辨率',get:r=>`${r.width}×${r.height}`},{label:'CPU P50 增量',get:r=>r.cpu_delta_ms===null?'未测':`${r.cpu_delta_ms.toFixed(3)} ms`},{label:'GPU P50 增量',get:r=>r.gpu_delta_ms===null?'未测':`${r.gpu_delta_ms.toFixed(3)} ms`},{label:'CPU 相对变化',get:r=>r.cpu_delta_percent===null?'未测':`${r.cpu_delta_percent.toFixed(2)}%`},{label:'GPU 相对变化',get:r=>r.gpu_delta_percent===null?'未测':`${r.gpu_delta_percent.toFixed(2)}%`}],'B 全效果与组合关闭结果不完整。'));
    if(payload.performance_insights?.frame_deltas?.length)section.append(table('阶段帧时间变化（同设备 / 同分辨率 P50）',payload.performance_insights.frame_deltas,[{label:'对照',get:r=>r.comparison},{label:'分辨率',get:r=>`${r.width}×${r.height}`},{label:'CPU P50 变化',get:r=>r.cpu_delta_ms===null?'未测':`${r.cpu_delta_ms.toFixed(3)} ms`},{label:'CPU 相对变化',get:r=>r.cpu_delta_percent===null?'未测':`${r.cpu_delta_percent.toFixed(2)}%`},{label:'GPU P50 变化',get:r=>r.gpu_delta_ms===null?'未测':`${r.gpu_delta_ms.toFixed(3)} ms`},{label:'GPU 相对变化',get:r=>r.gpu_delta_percent===null?'未测':`${r.gpu_delta_percent.toFixed(2)}%`}],'缺少跨版本默认场景帧时间。'));
    if(payload.performance_insights?.top_gpu_stages?.length){const insights=el('div','insight-grid');payload.performance_insights.top_gpu_stages.forEach((item,index)=>{const box=el('article','insight-card');box.append(el('span','section-kicker',`GPU 热点 ${index+1}`),el('h3','',`${item.stage} · P50 ${item.p50_ms.toFixed(3)} ms`),el('p','',item.suggestion));insights.append(box);});section.append(el('h3','subsection-title','GPU 阶段耗时热点与下一步检查'),insights);}
    const sourceLinks=el('div','source-links');(payload.benchmarks||[]).forEach((stage)=>sourceLinks.append(link(stage.source_url,`${stage.stage} benchmark.json`,'small-link')));if(payload.build_metrics?.source_url)sourceLinks.append(link(payload.build_metrics.source_url,'build_metrics.json','small-link'));section.append(sourceLinks);
    const buildRows=(payload.build_metrics?.builds||[]).map((b)=>({stage:b.stage||b.id||'—',status:b.status,preset:b.preset,wall:b._report_wall_seconds,shader:b._report_shader_seconds,peak:b._report_peak_bytes,bytes:b._report_directory_bytes,reason:b.notes||b.unavailable||b.measurement_notes,dir:b.build_directory}));
    const buildCols=[{label:'构建',get:r=>r.stage},{label:'状态',get:r=>r.status,status:true},{label:'Preset',get:r=>r.preset},{label:'冷构建',get:r=>fmt(r.wall,' s')},{label:'Shader 增量',get:r=>fmt(r.shader,' s')},{label:'峰值内存',get:r=>r.peak===null||r.peak===undefined?'未追踪':`${(r.peak/1048576).toFixed(1)} MiB`},{label:'目录大小',get:r=>r.bytes===null||r.bytes===undefined?'未采集':`${(r.bytes/1048576).toFixed(1)} MiB`},{label:'未采集 / 构建说明',get:r=>r.reason||'—'}];
    section.append(table('构建成本',buildRows,buildCols,'构建指标尚未运行。'));
    const deps=[];(payload.build_metrics?.builds||[]).forEach((b)=>{(b.dependencies||[]).forEach((d)=>deps.push({build:b.stage||b.id||'—',name:d.name,version:d.version,source:d.source,origin:d.origin,sha:d.sha256}));});
    if(deps.length)section.append(table('依赖来源追踪',deps,[{label:'构建',get:r=>r.build},{label:'依赖',get:r=>r.name},{label:'版本',get:r=>r.version},{label:'来源',get:r=>r.source},{label:'来源标识',get:r=>r.origin},{label:'SHA-256',get:r=>r.sha}],''));
    app.append(section);
  }
  function evidenceSections() {
    identitySection();
    assetSection();
    const evidenceLinks=(urls)=>{const box=el('div','evidence-links');urls.forEach((url,index)=>box.append(link(url,`证据 ${index+1} ↗`,'small-link')));return box;};
    const tests=table('自动化与工程验收',payload.tests||[],[{label:'检查',get:r=>r.id},{label:'状态',get:r=>r.status,status:true},{label:'说明',get:r=>r.summary||r.failure_reason||'未运行'},{label:'命令',get:r=>r.command||'—'},{label:'指标',get:r=>JSON.stringify(r.metrics||{})},{label:'证据文件',get:r=>evidenceLinks(r.evidence_urls||[])},{label:'日志',get:r=>r.log_url,link:true,linkLabel:'查看日志'}]);app.append(tests);
    app.append(table('审美与画面评价（人工判断）',payload.evaluations||[],[{label:'项目',get:r=>r.id},{label:'检查内容',get:r=>r.description},{label:'状态',get:r=>r.status,status:true},{label:'观察',get:r=>r.summary||r.failure_reason||'未评估'},{label:'评审者 / 时间',get:r=>`${r.evaluator||'未记录'} · ${r.evaluated_at_utc||'未记录'}`},{label:'原图证据',get:r=>evidenceLinks(r.evidence_urls||[])}]));
    if(payload.compatibility?.length){const wrap=el('section','data-section');wrap.append(el('div','section-kicker','04 / 配置一致性'),el('h2','','对照输入与实际差异'));payload.compatibility.forEach((pair)=>{const box=el('details','difference-details');const summary=el('summary','',`${pair.name} · ${pair.equal?'一致':pair.informational?'观察到信息性差异':'存在差异'}`);box.append(summary);if(pair.differences?.length){const ul=el('ul');pair.differences.forEach((d)=>ul.append(el('li','',`${d.path}: ${JSON.stringify(d.left)} → ${JSON.stringify(d.right)}`)));box.append(ul);}wrap.append(box);});app.append(wrap);}
    const sources=[...(payload.manifest_sources||[]),...(payload.test_sources||[])];
    if(sources.length){const links=el('div','source-links');sources.forEach((s)=>links.append(link(s.url,s.label,'small-link')));app.append(links);}
  }
  function render() { app.replaceChildren(); addHeader(); imageSection(); motionSection(); performanceSection(); evidenceSections(); }
  render(); window.addEventListener('resize',updateViewport);
})();
