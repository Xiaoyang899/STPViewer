'use strict';
(async () => {
const $ = id => document.getElementById(id);
document.body.prepend($('shell').content.cloneNode(true));
const controls=document.querySelectorAll('body > header, body > main, body > footer');
for(const region of controls) region.inert=true;
function loading(text,percent) {
    $('loadingText').textContent=text+' · '+percent+'%';
    $('loadingProgress').value=percent;
}
try {
    loading('读取装配结构',0);
    await new Promise(resolve=>setTimeout(resolve,0));
    const model = JSON.parse($('model').textContent);
    const saved = JSON.parse($('review').textContent);
    const $all = selector => [...document.querySelectorAll(selector)];
    function element(tag, parent, text) {
        const el=document.createElement(tag);
        if (text!=null) el.textContent=text;
        parent.append(el);
        return el;
    }
    const num = value=>Number.isFinite(value)?value.toLocaleString('zh-CN',{maximumFractionDigits:5}):'—';
    const notify = text=>{ $('status').textContent=text; };
    const options=['style','projection','background','annotations','plane','offset','sectionAngle','sectionAxis',
                   'clipping','reverse','cap','explodeScope','explode','kind','snap','bend'];
    function setting(id) {return $(id).type==='checkbox'?'checked':'value';}
    $('title').textContent=model.title || '三维模型';
    document.title=$('title').textContent+' · STP Viewer';
    const canvas=$('canvas');
    const gl=canvas.getContext('webgl2',{antialias:true,alpha:false,stencil:true});
    if (!gl) throw Error('此浏览器无法使用 WebGL 2。请开启图形加速并重新打开此文件。');
    canvas.addEventListener('webglcontextlost', () => {
        $('error').textContent = '图形上下文已丢失，请刷新页面重新载入模型。';
        $('error').hidden = false;
    });
    function shader(type, source) {
        const s = gl.createShader(type);
        gl.shaderSource(s,source); gl.compileShader(s);
        if (!gl.getShaderParameter(s,gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(s));
        return s;
    }
    const program = gl.createProgram();
    gl.attachShader(program,shader(gl.VERTEX_SHADER,`#version 300 es
        in vec3 pos;
        uniform mat4 transform;
        uniform vec4 projection;
        out vec3 eye;
        void main() {
            eye=(transform*vec4(pos,1.0)).xyz;
            gl_Position=vec4(eye.xy*projection.xy,-eye.z*projection.z,1.0-eye.z*projection.w);
            gl_PointSize=6.0;
        }`));
    gl.attachShader(program,shader(gl.FRAGMENT_SHADER,`#version 300 es
        precision highp float;
        in vec3 eye;
        uniform vec4 paint;
        uniform vec4 cutting;
        uniform bool flatColor;
        out vec4 pixel;
        void main(){
            vec3 n=normalize(cross(dFdx(eye),dFdy(eye)));
            if (dot(cutting,vec4(eye,1.0))>0.0) discard;
            if(n.z<0.0)n=-n;
            float light=flatColor?1.0:0.58+0.42*max(0.0,dot(n,normalize(vec3(-0.4,0.55,0.9))));
            pixel=vec4(paint.rgb*light,paint.a);
        }`));
    gl.linkProgram(program);
    if (!gl.getProgramParameter(program,gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program));
    gl.useProgram(program);
    const attr = gl.getAttribLocation(program,'pos');
    const transform = gl.getUniformLocation(program,'transform');
    const projection = gl.getUniformLocation(program,'projection');
    const paint = gl.getUniformLocation(program,'paint');
    function upload(target, data) {
        const buffer = gl.createBuffer();
        gl.bindBuffer(target,buffer); gl.bufferData(target,data,gl.STATIC_DRAW);
        return buffer;
    }
    const add = (a,b) => [a[0]+b[0],a[1]+b[1],a[2]+b[2]];
    const sub = (a,b) => [a[0]-b[0],a[1]-b[1],a[2]-b[2]];
    const mult = (v,s) => [v[0]*s,v[1]*s,v[2]*s];
    const dot = (a,b) => a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    const cross = (a,b) => [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]];
    const norm = v => mult(v,1/(Math.hypot(...v)||1));
    const emptyBox = () => [[Infinity,Infinity,Infinity],[-Infinity,-Infinity,-Infinity]];
    function extend(box,p) {
        for (let k=0;k<3;++k) { box[0][k] = Math.min(box[0][k],p[k]); box[1][k] = Math.max(box[1][k],p[k]); }
    }
    function corners(box) {
        return Array.from({length:8},(_,i)=>[box[i&1][0],box[(i>>1)&1][1],box[(i>>2)&1][2]]);
    }
    const column = (m,k) => m.slice(4*k,4*k+3);
    function point(m,p) {
        return [0,1,2].map(k => m[k]*p[0]+m[k+4]*p[1]+m[k+8]*p[2]+m[k+12]);
    }
    const flat=gl.getUniformLocation(program,'flatColor');
    const clipUniform=gl.getUniformLocation(program,'cutting');
    const origin=[0,0,0], unit=[[1,0,0],[0,1,0],[0,0,1]];
    const axisVector=id=>unit[$(id).selectedIndex];
    const direction=(matrix,v)=>[0,1,2].map(i=>matrix[i]*v[0]+matrix[i+4]*v[1]+matrix[i+8]*v[2]);
    function rotate(v,a,degrees) {
        const t=degrees*Math.PI/180;
        return add(add(mult(v,Math.cos(t)),mult(cross(a,v),Math.sin(t))),mult(a,dot(v,a)*(1-Math.cos(t))));
    }
    function vertexArray(xyz,indices) {
        const vao=gl.createVertexArray();
        gl.bindVertexArray(vao);
        upload(gl.ARRAY_BUFFER,xyz);
        gl.enableVertexAttribArray(attr);
        gl.vertexAttribPointer(attr,3,gl.FLOAT,false,0,0);
        if (indices) upload(gl.ELEMENT_ARRAY_BUFFER,indices);
        return vao;
    }
    function prepareMesh(data,i) {
        const {p:xyz,i:indices,edgePoints:lines}=data;
        const vertices=data.vertices||[], edges=data.edges||[], surfaces=data.surfaces||[];
        const box=emptyBox();
        for(const coords of [xyz,lines]) for(let j=0;j<coords.length;j+=3) extend(box,coords.subarray(j,j+3));
        for(const v of vertices) extend(box,v);
        if(!Number.isFinite(box[0][0])) extend(box,origin);
        const ordered=edges.filter(e=>e.free||e.boundaryOnly).concat(edges.filter(e=>!e.free&&!e.boundaryOnly));
        const wireIndices=new Uint32Array(lines.length/3+edges.length);
        let end=0, freeEnd=0;
        for(const edge of ordered) {
            for(let k=0;k<edge.count;k++) wireIndices[end++]=edge.start+k;
            wireIndices[end++]=0xffffffff; // WebGL primitive restart between CAD edges
            if(edge.free||edge.boundaryOnly) freeEnd=end;
        }
        const pointsOnly=!indices.length && !lines.length;
        const props=data.props||{};
        const manual=saved.materials?.[i]||{};
        if(props.materialSource!=='step' && 'material' in manual) props.material=manual.material;
        if(props.densitySource!=='step' && 'density' in manual) props.density=manual.density;
        return {xyz,indices,box,lines,edges,vertices,surfaces,props,faces:data.faces,
            vao:vertexArray(xyz,indices),wire:vertexArray(pointsOnly?new Float32Array(vertices.flat()):lines,wireIndices),
            empty:!!data.empty,pointsOnly,freeEnd,end};
    }
    const meshes=[];
    for(let i=0;i<model.meshes.length;i++) {
        loading('加载零件 '+(i+1)+' / '+model.meshes.length,Math.floor(5+85*i/model.meshes.length));
        const data=await reviewCodec.mesh(model.meshes[i],model.format);
        meshes.push(prepareMesh(data,i));
        // The original script element remains the sole source for Save As.
        // Release decoded block strings as their GPU buffers become ready.
        model.meshes[i]=null;
    }
    model.meshes=null;
    loading('建立装配树和工程属性',90);
    const nodeMap=new Map(model.nodes.map(n=>[n.id,n]));
    const roots=[], leaves=model.nodes.filter(n=>n.mesh!==undefined);
    const geometry=leaves.filter(n=>!meshes[n.mesh].empty);
    const isLeaf=n=>n.mesh!==undefined;
    const selected=new Set();
    const colorCache=new Map();
    function color(code) {
        if(!colorCache.has(code)) colorCache.set(code,[3,5,7,1].map(i=>parseInt(code.slice(i,i+2),16)/255));
        return colorCache.get(code);
    }
    function runs(n) {
        const mesh=meshes[n.mesh];
        n.runs=[];
        let start=0;
        for(const [face,end,original] of mesh.faces) {
            const code=n.edits?.[face]||n.tint||n.faces?.[face]||n.paint||original||n.base;
            const previous=n.runs.at(-1);
            if(previous && previous.code===code) previous.count=end-previous.start;
            else n.runs.push({code,start,count:end-start,rgba:color(code)});
            start=end;
        }
    }
    function updateBounds(n) {
        n.matrix=n.applied.slice();
        n.matrix.splice(12,3,...add(column(n.matrix,3),add(n.grab,n.exploded)));
        n.bounds=emptyBox();
        for(const v of corners(meshes[n.mesh].box)) extend(n.bounds,point(n.matrix,v));
        n.centroid=mult(add(...n.bounds),.5);
    }
    function boundsOf(nodes) {
        const box=emptyBox();
        for(const n of nodes) {extend(box,n.bounds[0]);extend(box,n.bounds[1]);}
        return box;
    }
    for(const n of model.nodes) n.children=[];
    for(const n of model.nodes) {
        (nodeMap.get(n.parent)?.children||roots).push(n);
        if(!isLeaf(n)) {
            const option=element('option',$('explodeScope'),n.name);
            option.value=n.id;
            continue;
        }
        const edits=saved.instances?.[n.id]||{};
        n.initial=n.matrix;
        n.applied=edits.applied||n.initial;
        n.grab=edits.grab||origin;
        n.exploded=origin;
        n.visible=edits.visible??true;
        n.tint=edits.tint;
        n.edits=edits.edits||{};
        n.opacity=edits.opacity||0;
        runs(n);
        updateBounds(n);
    }
    for(const id of options) if(saved.settings?.[id]!=null) $(id)[setting(id)]=saved.settings[id];
    const allBounds=boundsOf(geometry);
    const radius=Math.max(Math.hypot(...sub(...allBounds)),1.e-5);
    const allCenter=mult(add(...allBounds),.5);
    const pi=Math.PI;
    const angles={iso:[-pi/4,Math.asin(1/Math.sqrt(3))],front:[-pi/2,0],back:[pi/2,0],
                  left:[pi,0],right:[0,0],top:[-pi/2,pi/2],bottom:[-pi/2,-pi/2]};
    let [az,el]=angles.iso, center=allCenter.slice(), scale=1;
    let picks=[], records=saved.records||[], frame=0, grab=false, pane='', faceHit=null;
    let pickedPlane=saved.plane||null, sectionCenter=saved.sectionCenter||allCenter;
    const cutOff=[0,0,0,-1];
    function isSelected(n) {
        for(let p=n;p;p=nodeMap.get(p.parent)) if(selected.has(p)) return true;
        return false;
    }
    const selectedLeaves=()=>leaves.filter(isSelected);
    function descendants(n) {
        return isLeaf(n)?[n]:n.children.flatMap(descendants);
    }
    function basis() {
        const z=[Math.cos(el)*Math.cos(az),Math.cos(el)*Math.sin(az),Math.sin(el)];
        const x=[-Math.sin(az),Math.cos(az),0];
        return [x,cross(z,x),z];
    }
    function fit() {
        const visible=geometry.filter(n=>n.visible);
        if (!visible.length) return;
        const box=emptyBox();
        for (const n of visible) {extend(box,n.bounds[0]);extend(box,n.bounds[1]);}
        center=mult(add(...box),.5);
        const [x,y]=basis();
        const aspect=Math.max(canvas.clientWidth,1)/Math.max(canvas.clientHeight,1);
        scale=0;
        for (const n of visible) for (const p of corners(n.bounds)) {
            const v=sub(p,center);
            scale=Math.max(scale,Math.abs(dot(x,v))/aspect,Math.abs(dot(y,v)));
        }
        scale=Math.max(scale*($("projection").value==="perspective"?1.26:1.12), radius*1.e-8);
        requestDraw();
    }
    function viewMatrix(m,axes) {
        const out=new Float32Array(16);
        for (let col=0;col<4;++col) {
            const v=col===3 ? sub(column(m,col),center) : column(m,col);
            for (let row=0;row<3;++row) out[col*4+row]=dot(v,axes[row]);
        }
        out[15]=1;
        return out;
    }
    function section() {
        if(!$('clipping').checked) return null;
        let anchor=sectionCenter, normal=[unit[2],unit[0],unit[1]][$('plane').selectedIndex];
        if(!normal) {
            if(!pickedPlane) return null;
            const m=nodeMap.get(pickedPlane.id).matrix;
            anchor=point(m,pickedPlane.local);
            normal=norm(direction(m,pickedPlane.axis));
        }
        normal=rotate(normal,axisVector('sectionAxis'),Number($('sectionAngle').value));
        anchor=add(anchor,mult(normal,Number($('offset').value)));
        if($('reverse').checked) normal=mult(normal,-1);
        return {anchor,normal};
    }
    const clipped=(p,cut)=>cut && dot(sub(p,cut.anchor),cut.normal)>radius*1.e-7;
    function camera() {
        const axes=basis();
        let depth=radius;
        for(const n of geometry) if(n.visible) depth=Math.max(depth,Math.hypot(...sub(n.centroid,center))+Math.hypot(...sub(...n.bounds)));
        const perspective=$('projection').value==='perspective'?1/Math.max(3*scale,depth*1.25):0;
        return {axes,depth,perspective,width:canvas.clientWidth,height:canvas.clientHeight};
    }
    function project(point3,c) {
        const v=sub(point3,center);
        const zoom=c.height/(2*scale*(1-dot(v,c.axes[2])*c.perspective));
        return [c.width/2+dot(v,c.axes[0])*zoom,c.height/2-dot(v,c.axes[1])*zoom];
    }
    const quad=vertexArray(new Float32Array([-1,-1,0,1,-1,0,-1,1,0,1,1,0]));
    // Count the clipped shell's crossings per pixel. Parity preserves through
    // holes without relying on uniform winding or convex section polygons.
    function drawCaps(c,cut,models) {
        const u=norm(cross(cut.normal,Math.abs(cut.normal[0])<.8?unit[0]:unit[1]));
        const v=cross(cut.normal,u);
        gl.enable(gl.STENCIL_TEST);
        gl.stencilMask(1);
        gl.uniform1i(flat,true);
        for(const [n,m] of models) {
            const mesh=meshes[n.mesh];
            if(!mesh.indices.length || mesh.props.validSolid===false) continue;
            const delta=dot(sub(n.centroid,cut.anchor),cut.normal);
            const size=Math.hypot(...sub(...n.bounds));
            if(Math.abs(delta)>size/2) continue;
            const anchor=sub(n.centroid,mult(cut.normal,delta));
            const capMatrix=[...mult(u,size),0,...mult(v,size),0,...cut.normal,0,...anchor,1];
            gl.clear(gl.STENCIL_BUFFER_BIT);
            gl.colorMask(false,false,false,false);
            gl.depthMask(false);
            gl.disable(gl.DEPTH_TEST);
            gl.stencilFunc(gl.ALWAYS,0,1);
            gl.stencilOp(gl.KEEP,gl.KEEP,gl.INVERT);
            gl.uniform4fv(clipUniform,cut.eye);
            gl.uniformMatrix4fv(transform,false,m);
            gl.bindVertexArray(mesh.vao);
            gl.drawElements(gl.TRIANGLES,mesh.indices.length,gl.UNSIGNED_INT,0);
            gl.enable(gl.DEPTH_TEST);
            gl.colorMask(true,true,true,true);
            gl.depthMask(true);
            gl.stencilFunc(gl.EQUAL,1,1);
            gl.stencilOp(gl.KEEP,gl.KEEP,gl.KEEP);
            gl.uniform4fv(clipUniform,cutOff);
            gl.uniformMatrix4fv(transform,false,viewMatrix(capMatrix,c.axes));
            gl.uniform4f(paint,.96,.66,.27,1);
            gl.bindVertexArray(quad);
            gl.drawArrays(gl.TRIANGLE_STRIP,0,4);
        }
        gl.disable(gl.STENCIL_TEST);
    }
    function draw() {
        frame=0;
        const c=camera(), cut=section();
        if(!c.width||!c.height) return;
        const dpr=Math.min(window.devicePixelRatio||1,2), pw=Math.round(c.width*dpr), ph=Math.round(c.height*dpr);
        if(canvas.width!==pw||canvas.height!==ph) {canvas.width=pw;canvas.height=ph;}
        gl.viewport(0,0,pw,ph);
        const background=color('#ff'+$('background').value.slice(1));
        gl.clearColor(...background);
        $('viewport').classList.toggle('dark',dot(background,[.299,.587,.114])<.5);
        gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
        gl.enable(gl.DEPTH_TEST);
        gl.uniform4f(projection,c.height/(scale*c.width),1/scale,.19/c.depth,c.perspective);
        if(cut) cut.eye=[...c.axes.map(a=>dot(a,cut.normal)),dot(sub(center,cut.anchor),cut.normal)];
        gl.uniform4fv(clipUniform,cut?.eye||cutOff);
        gl.uniform1i(flat,false);
        const transparent=[], models=[];
        const mode=$('style').value;
        if(mode==='edges') {gl.enable(gl.POLYGON_OFFSET_FILL);gl.polygonOffset(1,1);}
        for(const n of geometry) if(n.visible) {
            const m=viewMatrix(n.matrix,c.axes);
            models.push([n,m]);
            if(mode==='wire') continue;
            gl.uniformMatrix4fv(transform,false,m);
            gl.bindVertexArray(meshes[n.mesh].vao);
            for(const run of n.runs) {
                const rgba=run.rgba;
                const alpha=rgba[3]*(1-n.opacity/100);
                const selectedColor=isSelected(n)&&!(pane==='display'&&$('colorMode').value==='face');
                const fill=selectedColor?[.10,.64,.79,alpha]:[rgba[0],rgba[1],rgba[2],alpha];
                if(alpha<.999) transparent.push({n,m,fill,run,depth:dot(n.centroid,c.axes[2])});
                else {
                    gl.uniform4fv(paint,fill);
                    gl.drawElements(gl.TRIANGLES,run.count,gl.UNSIGNED_INT,run.start*4);
                }
            }
        }
        if(transparent.length) {
            gl.enable(gl.BLEND);
            gl.blendFunc(gl.SRC_ALPHA,gl.ONE_MINUS_SRC_ALPHA);
            gl.depthMask(false);
            for(const {n,m,fill,run} of transparent.sort((a,b)=>a.depth-b.depth)) {
                gl.uniformMatrix4fv(transform,false,m);
                gl.bindVertexArray(meshes[n.mesh].vao);
                gl.uniform4fv(paint,fill);
                gl.drawElements(gl.TRIANGLES,run.count,gl.UNSIGNED_INT,run.start*4);
            }
            gl.disable(gl.BLEND);
            gl.depthMask(true);
        }
        gl.disable(gl.POLYGON_OFFSET_FILL);
        gl.uniform1i(flat,true);
        if(cut&&$('cap').checked&&mode!=='wire') drawCaps(c,cut,models);
        gl.uniform4fv(clipUniform,cut?.eye||cutOff);
        gl.depthFunc(gl.LEQUAL);
        for(const [n,m] of models) {
            const mesh=meshes[n.mesh];
            const count=mode==='shaded' && mesh.indices.length?mesh.freeEnd:mesh.end;
            if(!count&&!mesh.pointsOnly) continue;
            gl.uniformMatrix4fv(transform,false,m);
            gl.bindVertexArray(mesh.wire);
            let lineColor=mode==='edges'?[.12,.19,.24,1]:color(n.tint||n.paint||n.base);
            if(isSelected(n)) lineColor=[0,.55,.8,1];
            gl.uniform4fv(paint,lineColor);
            if(mesh.pointsOnly) gl.drawArrays(gl.POINTS,0,mesh.vertices.length);
            else gl.drawElements(gl.LINE_STRIP,count,gl.UNSIGNED_INT,0);
        }
        gl.depthFunc(gl.LESS);
        drawMarks(c,cut);
        drawCube(c.axes);
    }
    function requestDraw() {if(!frame) frame=requestAnimationFrame(draw);}
    function svg(parent,tag,attrs,text) {
        const el=document.createElementNS('http://www.w3.org/2000/svg',tag);
        for(const [key,value] of Object.entries(attrs)) el.setAttribute(key,value);
        if(text) el.textContent=text;
        parent.append(el);
        return el;
    }
    function align(view) {
        if(!angles[view]) return;
        [az,el]=angles[view];
        $('projection').value='ortho';
        $('view').value=view;
        fit();
        requestDraw();
    }
    let cubeOrientation;
    function drawCube(axes) {
        // Keep the same interactive faces during zoom, selection and resize.
        if(cubeOrientation?.[0]===az&&cubeOrientation[1]===el) return;
        cubeOrientation=[az,el];
        const cube=$('cube');
        cube.replaceChildren();
        const xy=v=>[dot(v,axes[0]),-dot(v,axes[1])];
        // Same orthographic overlay as AIS_ViewCube. Each axis lies on two
        // negative boundary planes. If either faces the eye the axis is in
        // front of the box, otherwise draw it first for proper occlusion.
        const base=[-19,-19,-19], [ox,oy]=xy(base);
        const foreground=[];
        unit.forEach((axis,i)=>{
            const [x,y]=xy(axis), length=Math.hypot(x,y);
            const group=svg(cube,'g',{});
            if(axes[2][(i+1)%3]<0||axes[2][(i+2)%3]<0) foreground.push(group);
            const fill=['#c73b3d','#21854d','#2e66c2'][i];
            if(length>.01) {
                const dx=1.55*y/length,dy=-1.55*x/length;
                svg(group,'line',{x1:ox,y1:oy,x2:ox+28.8*x,y2:oy+28.8*y,stroke:fill,'stroke-width':1.1});
                svg(group,'path',{d:`M${ox+36*x} ${oy+36*y}L${ox+28.8*x+dx} ${oy+28.8*y+dy}l${-2*dx} ${-2*dy}Z`,fill});
            }
            if(length>.15||axes[2][i]>0)
                svg(group,'text',{x:ox+43.2*x,y:oy+43.2*y,fill},'XYZ'[i]);
        });
        const faces=[['right','右','left','左'],['back','后','front','前'],['top','顶','bottom','底']];
        for(let i=0;i<3;i++) {
            const axis=unit[i], d=dot(axis,axes[2]), sign=Math.sign(d);
            if(Math.abs(d)<.015) continue;
            const normal=mult(axis,sign), u=unit[(i+1)%3], v=unit[(i+2)%3];
            const corners=[[-1,-1],[1,-1],[1,1],[-1,1]].map(([a,b])=>xy(mult(add(normal,add(mult(u,a),mult(v,b))),17)));
            const [view,label]=faces[i].slice(sign>0?0:2);
            const face=svg(cube,'polygon',{points:corners.join(' '),fill:['#b4c5d6','#c0d0df','#d1e0ed'][i],
                'data-view':view,'aria-label':label+'视图',role:'button',tabindex:0});
            face.onkeydown=e=>{if(e.key==='Enter'||e.key===' ') {e.preventDefault();align(view);}};
            if(Math.abs(d)>.15) {
                // Z is up on all four sides. Top and bottom use +Y and -Y.
                // Project local right and down to SVG's screen coordinates.
                const up=i===2?mult(unit[1],sign):unit[2];
                const [rx,ry]=xy(cross(up,normal)), [dx,dy]=xy(mult(up,-1));
                const [x,y]=xy(mult(normal,17));
                svg(cube,'text',{transform:`matrix(${rx} ${ry} ${dx} ${dy} ${x} ${y})`,fill:'#18242e'},label);
            }
        }
        cube.append(...foreground);
    }
    function intersectsBox(origin,dir,box,maxT) {
        let near=0,far=maxT;
        for (let i=0;i<3;i++) {
            if (Math.abs(dir[i])<1.e-18) {
                if (origin[i]<box[0][i] || origin[i]>box[1][i]) return false;
                continue;
            }
            const a=(box[0][i]-origin[i])/dir[i], b=(box[1][i]-origin[i])/dir[i];
            near=Math.max(near,Math.min(a,b));far=Math.min(far,Math.max(a,b));
            if (far<near) return false;
        }
        return true;
    }
    function hitTriangle(p,d,a,b,c) {
        const ab=sub(b,a),ac=sub(c,a);
        const v=cross(d,ac), det=dot(ab,v);
        if (Math.abs(det)<1.e-14*Math.hypot(...ab)*Math.hypot(...v)) return Infinity;
        if (det===0) return Infinity;
        const delta=sub(p,a), u=dot(delta,v)/det;
        if (u<0 || u>1) return Infinity;
        const q=cross(delta,ab), s=dot(d,q)/det;
        if (s<0 || u+s>1) return Infinity;
        const t=dot(ac,q)/det;
        return t>=0 ? t : Infinity;
    }
    function pick(e) {
        const rect=canvas.getBoundingClientRect(), c=camera(), cut=section();
        const [x,y,z]=c.axes;
        const mouse=[e.clientX-rect.left,e.clientY-rect.top];
        const dx=(mouse[0]-c.width/2)*2*scale/c.height,dy=(c.height/2-mouse[1])*2*scale/c.height;
        const plane=add(center,add(mult(x,dx),mult(y,dy)));
        const start=c.perspective?add(center,mult(z,1/c.perspective)):add(plane,mult(z,2*c.depth));
        const dir=norm(sub(plane,start));
        let near=Infinity, best=null;
        for(const n of geometry) {
            if(!n.visible||!intersectsBox(start,dir,n.bounds,near)) continue;
            const m=n.matrix, axes=[column(m,0),column(m,1),column(m,2)], s2=dot(axes[0],axes[0]);
            const local=v=>axes.map(axis=>dot(axis,v)/s2);
            const p=local(sub(start,column(m,3))), d=local(dir), mesh=meshes[n.mesh];
            const vertex=i=>mesh.xyz.subarray(mesh.indices[i]*3,mesh.indices[i]*3+3);
            for(let i=0;i<mesh.indices.length;i+=3) {
                const t=hitTriangle(p,d,vertex(i),vertex(i+1),vertex(i+2));
                if(t>=near) continue;
                const world=add(start,mult(dir,t));
                if(clipped(world,cut)) continue;
                near=t;
                best={node:n,local:add(p,mult(d,t)),index:i};
            }
        }
        if(best) {
            const mesh=meshes[best.node.mesh];
            best.face=mesh.faces.find(f=>f[1]>best.index)?.[0];
            best.surface=mesh.surfaces[best.face-1];
        }
        const measuring=pane==='measurement', kind=$('kind').value, snap=$('snap').value;
        const edgePick=measuring&&kind!=='area'&&(['length','radius','diameter'].includes(kind)||['axis','center'].includes(snap));
        const vertexPick=measuring&&snap==='vertex'&&!['length','radius','diameter','area'].includes(kind);
        let closest=vertexPick?15:10, feature=null;
        for(const n of geometry) {
            if(!n.visible) continue;
            const mesh=meshes[n.mesh];
            if(mesh.indices.length&&!edgePick&&!vertexPick&&!mesh.freeEnd) continue;
            const projected=corners(n.bounds).map(v=>project(v,c));
            if(mouse.some((a,k)=>projected.every(v=>v[k]>a+closest)||projected.every(v=>v[k]<a-closest))) continue;
            function candidate(local,dist,extra) {
                if(dist>=closest) return;
                const world=point(n.matrix,local);
                if(clipped(world,cut)) return;
                if(dot(sub(world,start),dir)>near+scale*30/c.height) return;
                closest=dist; feature={node:n,local,...extra};
            }
            if(vertexPick||mesh.pointsOnly) {
                for(const local of mesh.vertices) {
                    const [a,b]=project(point(n.matrix,local),c);
                    candidate(local,Math.hypot(a-mouse[0],b-mouse[1]),{vertex:true});
                }
                continue;
            }
            for(const edge of mesh.edges) {
                if(!edgePick&&mesh.indices.length&&!edge.free&&!edge.boundaryOnly) continue;
                if(edgePick&&['radius','diameter'].includes(kind)&&!edge.radius) continue;
                let previous, a;
                for(let i=edge.start;i<edge.start+edge.count;i++) {
                    const next=Array.from(mesh.lines.subarray(3*i,3*i+3));
                    const b=project(point(n.matrix,next),c);
                    if(previous) {
                        const u=b[0]-a[0],v=b[1]-a[1];
                        const t=Math.min(1,Math.max(0,((mouse[0]-a[0])*u+(mouse[1]-a[1])*v)/(u*u+v*v||1)));
                        const dist=Math.hypot(mouse[0]-a[0]-t*u,mouse[1]-a[1]-t*v);
                        if(dist<closest) candidate(add(previous,mult(sub(next,previous),t)),dist,{edge});
                    }
                    previous=next; a=b;
                }
            }
        }
        return feature||best;
    }
    function select(n,toggle=false) {
        if(!toggle) selected.clear();
        if(n) {
            if(toggle&&selected.has(n)) selected.delete(n);
            else selected.add(n);
            for(let p=nodeMap.get(n.parent);p;p=nodeMap.get(p.parent)) p.expand(true);
            n.button.scrollIntoView({block:'nearest'});
        }
        for(const item of model.nodes) {
            if(isSelected(item)) item.button.setAttribute('aria-current','true');
            else item.button.removeAttribute('aria-current');
        }
        if(!n||n!==faceHit?.node) faceHit=null;
        updateStatus();
        showProperties();
        requestDraw();
    }
    function updateStatus() {
        if(pane==='measurement') notify($('measureHint').textContent);
        else if(grab) notify('抓手已开启 · 拖动零件临时摆放');
        else {
            const count=selectedLeaves().length;
            notify('显示 '+leaves.filter(n=>n.visible).length+' / '+leaves.length+' 个实例'+
                (count?'　选中 '+count+' 个 · '+[...selected][0].name:''));
        }
    }
    function updateVisibility() {
        function count(n) {
            let total=isLeaf(n)?1:0, visible=n.visible?1:0;
            for(const child of n.children) {
                const [t,v]=count(child);total+=t;visible+=v;
            }
            n.checkbox.checked=visible===total;
            n.checkbox.indeterminate=visible>0&&visible<total;
            return [total,visible];
        }
        for(const n of roots) count(n);
        if(picks.some(p=>!nodeMap.get(p.id).visible)) picks=[];
        showProperties();updateStatus();requestDraw();
    }
    function context(n,e) {
        if(n&&!isSelected(n)) select(n);
        for(const id of ['isolate','hide','transparent','inspect']) $(id).disabled=!n;
        const menu=$('menu');
        menu.hidden=false;
        menu.style.left=Math.max(0,Math.min(e.clientX,innerWidth-menu.offsetWidth-4))+'px';
        menu.style.top=Math.max(0,Math.min(e.clientY,innerHeight-menu.offsetHeight-4))+'px';
    }
    document.addEventListener('pointerdown',e=>{if(!$('menu').contains(e.target)) $('menu').hidden=true;});
    $('menu').onclick=()=>{$('menu').hidden=true;};
    $('sidebar').oncontextmenu=e=>{e.preventDefault();context(null,e);};
    function createTree(nodes,parent,level) {
        const list=element('ul',parent);
        for(const n of nodes) {
            n.li=element('li',list);
            const row=element('div',n.li);
            row.className='row';
            row.oncontextmenu=e=>{e.stopPropagation();e.preventDefault();context(n,e);};
            const toggle=element(n.children.length?'button':'span',row);
            toggle.className=n.children.length?'disclose':'spacer';
            const box=element('input',row);
            box.type='checkbox';box.setAttribute('aria-label','显示 '+n.name);
            box.onchange=()=>{for(const leaf of descendants(n)) leaf.visible=box.checked;updateVisibility();};
            n.checkbox=box;
            n.button=element('button',row,n.name||'未命名');
            n.button.className='name';
            n.button.onclick=e=>select(n,e.metaKey||e.ctrlKey);
            if(n.children.length) {
                const childList=createTree(n.children,n.li,level+1);
                n.expand=open=>{
                    childList.hidden=!open;
                    toggle.textContent=open?'▾':'▸';
                    toggle.setAttribute('aria-expanded',String(open));
                };
                toggle.setAttribute('aria-label','展开或折叠 '+n.name);
                toggle.onclick=()=>n.expand(childList.hidden);
                n.expand(level===0);
            }
        }
        return list;
    }
    createTree(roots,$('tree'),0);
    $('search').oninput=()=>{
        const search=$('search').value.toLowerCase().trim();
        function filter(n,path) {
            const full=path+'/'+n.name.toLowerCase();
            let match=full.includes(search);
            for(const child of n.children) if(filter(child,full)) match=true;
            n.li.hidden=!match;
            if(search&&match) n.expand?.(true);
            return match;
        }
        for(const root of roots) filter(root,'');
    };
    $('showContext').onclick=$('showAll').onclick=()=>{
        for(const n of leaves) n.visible=true;
        updateVisibility();fit();
    };
    $('isolate').onclick=()=>{
        if(!selected.size) return;
        for(const n of leaves) n.visible=isSelected(n);
        updateVisibility();fit();
    };
    $('hide').onclick=()=>{for(const n of selectedLeaves()) n.visible=false;updateVisibility();};
    $('inspect').onclick=async()=>{
        if(viewportOnly) await leaveFullscreen();
        openPane('properties');
    };
    $('toggleTree').onclick=()=>{
        $('sidebar').hidden=!$('sidebar').hidden;
        $('toggleTree').setAttribute('aria-expanded',String(!$('sidebar').hidden));
    };
    function isPicking(panel) {
        return panel==='measurement'||(panel==='sectionPanel'&&$('plane').value==='picked')
            ||(panel==='display'&&$('colorMode').value==='face');
    }
    function openPane(next) {
        if(pane==='measurement'&&next!==pane) {picks=[];$('result').hidden=true;}
        if(isPicking(next)) setGrab(false);
        pane=next;
        $('drawer').hidden=!pane;
        for(const article of $all('article')) article.hidden=article.id!==pane;
        for(const b of $all('[data-pane]')) b.setAttribute('aria-pressed',String(b.dataset.pane===pane));
        if(pane==='measurement') {measurementControls();refreshRecords();}
        showProperties();updateStatus();requestDraw();
    }
    for(const b of $all('[data-pane]')) b.onclick=()=>openPane(b.dataset.pane===pane?'':b.dataset.pane);
    $('close').onclick=()=>openPane('');
    // Hide only the surrounding UI. Keep the same WebGL scene, camera,
    // selection, drawer and tree state for native and in-page fullscreen.
    const fullscreen=$('fullscreen');
    let viewportOnly=false, pendingFullscreen=false, previousFocus=null;
    function setViewportOnly(active) {
        if(viewportOnly===active) return;
        finishDrag();
        if(active) previousFocus=document.activeElement;
        viewportOnly=active;
        $('menu').hidden=true;
        document.body.classList.toggle('viewport-only',active);
        fullscreen.classList.toggle('leaving',!active);
        fullscreen.setAttribute('aria-pressed',String(active));
        fullscreen.title=active?'退出模型全屏':'全屏查看模型';
        fullscreen.setAttribute('aria-label',fullscreen.title);
        (active?canvas:previousFocus)?.focus({preventScroll:true});
        requestDraw();
    }
    async function leaveFullscreen() {
        if(document.fullscreenElement===document.documentElement) {
            try {await document.exitFullscreen();}
            catch {if(document.fullscreenElement) return;}
        }
        setViewportOnly(false);
    }
    fullscreen.onclick=async()=>{
        if(pendingFullscreen) return;
        pendingFullscreen=true;
        try {
            if(viewportOnly) await leaveFullscreen();
            else {
                setViewportOnly(true);
                // Start in the same user gesture. Browsers may reject a
                // delayed call, or disallow fullscreen on local documents.
                try {await document.documentElement.requestFullscreen();}
                catch {fullscreen.title='退出页内全屏';}
            }
        } finally {pendingFullscreen=false;}
    };
    document.addEventListener('fullscreenchange',()=>{
        setViewportOnly(document.fullscreenElement===document.documentElement);
    });
    $('fit').onclick=fit;
    $('view').onchange=()=>align($('view').value);
    $('projection').onchange=fit;
    for(const id of ['style','background','annotations']) $(id).oninput=requestDraw;
    $('colorMode').oninput=()=>{
        if($('colorMode').value==='face') setGrab(false);
        requestDraw();
    };
    for(const field of $all('#sectionPanel input,#sectionPanel select')) field.oninput=()=>{
        if(field.id==='plane') {
            if(field.value==='picked') setGrab(false);
            pickedPlane=null;
            $('planeHint').textContent=field.value==='picked'?'点击模型上的平面作为剖切基准。':'基准面经过可见模型中心。';
        }
        if(field.id==='plane'||field.id==='clipping'||!$('clipping').checked) {
            const visible=geometry.filter(n=>n.visible);
            sectionCenter=visible.length?mult(add(...boundsOf(visible)),.5):allCenter;
        }
        if(field.id!=='clipping') $('clipping').checked=true;
        requestDraw();
    };
    const undo=[], redo=[];
    function captureAppearance(nodes) {
        return nodes.map(n=>({n,tint:n.tint,opacity:n.opacity,edits:{...n.edits}}));
    }
    function syncHistory() {
        $('undo').disabled=!undo.length;$('redo').disabled=!redo.length;
        requestDraw();
    }
    function editAppearance(nodes,action) {
        if(!nodes.length) return notify('请先选中零件');
        undo.push(captureAppearance(nodes));
        if(undo.length>40) undo.shift();
        redo.length=0;
        for(const n of nodes) {action(n);runs(n);}
        select(null);
        syncHistory();
    }
    function step(from,to) {
        const previous=from.pop();
        if(!previous) return;
        to.push(captureAppearance(previous.map(a=>a.n)));
        for(const {n,...state} of previous) {Object.assign(n,state);runs(n);}
        syncHistory();
    }
    $('undo').onclick=()=>step(undo,redo);
    $('redo').onclick=()=>step(redo,undo);
    $('applyColor').onclick=()=>{
        const tint='#ff'+$('color').value.slice(1);
        if($('colorMode').value==='face') {
            if(!faceHit?.face) return notify('点击模型表面选面后应用颜色');
            editAppearance([faceHit.node],n=>{n.edits[faceHit.face]=tint;});
        } else editAppearance(selectedLeaves(),n=>{n.tint=tint;n.edits={};});
    };
    $('restoreColor').onclick=()=>editAppearance(selected.size?selectedLeaves():leaves,n=>{
        n.tint=null;n.edits={};n.opacity=0;
    });
    $('random').onclick=()=>{
        const groups=new Map();
        editAppearance(leaves,n=>{
            const key=meshes[n.mesh].props.name||n.name;
            if(!groups.has(key)) {
                const channel=()=>Math.floor(60+Math.random()*170).toString(16);
                groups.set(key,'#ff'+channel()+channel()+channel());
            }
            n.tint=groups.get(key);n.edits={};
        });
    };
    $('opacity').oninput=()=>{$('opacityText').value=$('opacity').value+'%';};
    $('opacity').onchange=()=>editAppearance($('onlySelected').checked?selectedLeaves():leaves,n=>{n.opacity=Number($('opacity').value);});
    $('transparent').onclick=()=>editAppearance(selectedLeaves(),n=>{n.opacity=70;});
    function setGrab(value) {
        finishDrag();
        if(value&&isPicking(pane)) openPane('');
        grab=value;
        $('grab').setAttribute('aria-pressed',String(grab));
        $('viewportGrab').setAttribute('aria-pressed',String(grab));
        $('viewportGrab').title=grab?'关闭抓手 · 恢复旋转':'开启抓手 · 拖动单个零件';
        canvas.style.cursor=grab?'grab':'';
        updateStatus();
    }
    $('viewportGrab').onclick=$('grab').onclick=()=>setGrab(!grab);
    function explode() {
        for(const n of leaves) {n.exploded=origin;updateBounds(n);}
        const target=$('explodeScope').value;
        let groups=target===''?roots:nodeMap.get(Number(target)).children;
        while(groups.length===1&&groups[0].children.length) groups=groups[0].children;
        const value=Number($('explode').value);
        $('explodeText').value=value+'%';
        if(value&&groups.length>1) {
            const branches=groups.map(g=>descendants(g).filter(n=>!meshes[n.mesh].empty)).filter(branch=>branch.length);
            if(branches.length<2) return requestDraw();
            const midpoint=mult(add(...boundsOf(branches.flat())),.5);
            branches.forEach((branch,i)=>{
                let delta=sub(mult(add(...boundsOf(branch)),.5),midpoint);
                if(Math.hypot(...delta)<radius*1.e-8) delta=mult(unit[i%3],radius*.25*(i%2?1:-1));
                for(const n of branch) {
                    n.exploded=mult(delta,value/50);updateBounds(n);
                }
            });
        }
        requestDraw();
    }
    $('explodeScope').onchange=()=>{explode();fit();};
    $('explode').oninput=explode;
    $('explode').onchange=fit;
    $('restoreTemp').onclick=()=>{
        finishDrag();
        for(const n of leaves) n.grab=origin;
        $('explode').value=0;explode();
    };
    function adjust(operation) {
        const targets=geometry.filter(isSelected);
        if(!targets.length) return notify('先选择要调整的实例');
        const input=['tx','ty','tz','angle'].map(id=>$(id).valueAsNumber);
        if(!input.every(Number.isFinite)) return notify('请输入有效数值');
        const delta=input.slice(0,3),axis=axisVector('axis');
        const box=emptyBox();
        for(const n of targets) for(const v of corners(meshes[n.mesh].box)) extend(box,point(n.applied,v));
        const pivot=$('pivot').value==='box'?mult(add(...box),.5):origin;
        for(const n of targets) {
            const m=n.applied.slice(), t=column(m,3);
            if(operation==='reset') n.applied=n.initial;
            else if(operation==='move') {
                m.splice(12,3,...add(t,delta));n.applied=m;
            } else {
                for(let i=0;i<3;i++) m.splice(4*i,3,...rotate(column(m,i),axis,input[3]));
                m.splice(12,3,...add(rotate(sub(t,pivot),axis,input[3]),pivot));
                n.applied=m;
            }
        }
        explode();fit();
    }
    $('move').onclick=()=>adjust('move');
    $('rotate').onclick=()=>adjust('rotate');
    $('restorePosition').onclick=()=>adjust('reset');
    function measurementControls() {
        const kind=$('kind').value;
        const path=['path','harness'].includes(kind);
        $('finish').hidden=!path;
        $('bendRow').hidden=kind!=='harness';
        $('snapRow').hidden=!path&&!['distance','angle'].includes(kind);
        for(const option of $('snap').options) {
            const vector=['axis','plane'].includes(option.value);
            option.disabled=kind==='angle'?!vector:path&&vector;
        }
        if($('snap').selectedOptions[0].disabled) $('snap').value=kind==='angle'?'plane':'surface';
        const hints={distance:'依次拾取两个特征，可切换捕捉类型。',angle:'依次选择两条轴线或两个平面，也可混选。',
            area:'点击待测的 CAD 面。',length:'点击 CAD 边线。',radius:'点选圆弧、圆柱面或球面。',diameter:'点选圆弧、圆柱面或球面。'};
        $('measureHint').textContent=hints[kind]||'按顺序拾取路径点，随后点击完成路径。';
        updateStatus();
    }
    function worldPick(p) {
        const m=nodeMap.get(p.id).matrix;
        return {p:point(m,p.local),axis:p.axis?norm(direction(m,p.axis)):null,type:p.type};
    }
    const clamp=v=>Math.min(1,Math.max(-1,v));
    function separation(a,b) {
        const v=sub(a.p,b.p);
        if(!a.axis&&!b.axis) return Math.hypot(...v);
        if(!a.axis) return separation(b,a);
        if(!b.axis) return a.type==='plane'?Math.abs(dot(v,a.axis)):Math.hypot(...cross(v,a.axis));
        const d=cross(a.axis,b.axis);
        if(a.type!==b.type) {
            const plane=a.type==='plane'?a:b;
            return Math.abs(dot(a.axis,b.axis))<1e-10?Math.abs(dot(v,plane.axis)):0;
        }
        if(Math.hypot(...d)<1e-10) return separation(a,{p:b.p});
        return a.type==='plane'?0:Math.abs(dot(v,norm(d)));
    }
    function calculate(record) {
        const {kind,points,bend}=record;
        const coords=points.map(worldPick);
        let value=points[0].value, units=kind==='area'?' mm²':' mm';
        const [a,b]=coords;
        if(kind==='distance') value=separation(a,b);
        if(kind==='angle') {
            const rad=Math.acos(clamp(Math.abs(dot(a.axis,b.axis))));
            value=(a.type===b.type?rad:pi/2-rad)*180/pi;
            units='°';
        }
        if(kind==='path'||kind==='harness') {
            const segments=coords.slice(1).map((v,i)=>sub(v.p,coords[i].p));
            const lengths=segments.map(v=>Math.hypot(...v));
            if(lengths.some(d=>d<1.e-7)) return '路径含重合点，请重新选点';
            value=lengths.reduce((a,b)=>a+b,0);
            if(kind==='harness') {
                const remaining=lengths.slice();
                for(let i=1;i<segments.length;i++) {
                    const angle=Math.acos(clamp(dot(norm(segments[i-1]),norm(segments[i]))));
                    const trim=bend*Math.tan(angle/2);
                    remaining[i-1]-=trim;
                    remaining[i]-=trim;
                    value+=bend*angle-2*trim;
                }
                if(remaining.some(d=>d< -1.e-7)) return '弯曲半径超出路径段可用长度';
            }
        }
        const approximate=points.some(p=>p.type==='surface');
        const reference=points.some(p=>p.axis)&&kind==='distance'?' · 无限延伸':'';
        const suffix=kind==='harness'?' · R '+num(bend)+' mm':'';
        const name=Array.from($('kind').options).find(o=>o.value===kind).text;
        return name+(approximate?' ≈ ':' ')+num(value)+units+suffix+(approximate?' · 网格近似':' · CAD 特征')+reference;
    }
    function result(text) {
        $('result').textContent=text;
        $('result').hidden=!text;
    }
    function finishMeasurement() {
        const kind=$('kind').value, bend=$('bend').valueAsNumber;
        if(!picks.length||(['path','harness'].includes(kind)&&picks.length<2)) return result('请至少选择两个点');
        if(kind==='harness'&&!(bend>0)) return result('请输入大于零的中心线弯曲半径');
        const record={kind,points:picks,bend,visible:true};
        const label=calculate(record);
        result(label);
        if(kind==='harness'&&label.includes('超出')) return;
        records.push(record);
        picks=[];
        refreshRecords();requestDraw();
    }
    function measureHit(hit) {
        if(!hit) return result('未捕捉到目标，请靠近可见特征拾取');
        const kind=$('kind').value, snap=$('snap').value;
        const s=hit.surface, edge=hit.edge, f=edge||s;
        const scaleFactor=Math.hypot(...column(hit.node.matrix,0));
        const p={id:hit.node.id,local:hit.local,type:snap};
        let single=true;
        if(kind==='area') {
            if(!Number.isFinite(s?.area)) return result('此处缺少 CAD 面面积');
            p.type='area';p.value=s.area*scaleFactor**2;
        } else if(kind==='length') {
            if(!Number.isFinite(edge?.length)) return result('请靠近真实 CAD 边线');
            p.type='length';p.value=edge.length*scaleFactor;
        } else if(kind==='radius'||kind==='diameter') {
            if(!Number.isFinite(f?.radius)) return result('请选择圆弧、圆柱面或球面');
            p.type=kind;p.value=f.radius*scaleFactor*(kind==='diameter'?2:1);
            p.local=f.center||f.point||hit.local;
        } else {
            single=false;
            if(snap==='vertex'&&!hit.vertex) return result('请靠近 CAD 顶点');
            if(snap==='center') {
                if(!f?.center) return result('请选择圆边或球面');
                p.local=f.center;
            }
            if(snap==='axis'||snap==='plane') {
                if(!f?.axis||(snap==='plane')!==(f.kind==='plane')) return result('请点选对应的直线、旋转面或平面');
                p.local=f.point||f.center;p.axis=f.axis;
            }
        }
        if(picks.length&&Math.hypot(...sub(worldPick(picks.at(-1)).p,worldPick(p).p))<1e-7&&['path','harness'].includes(kind))
            return result('相邻路径点重合，请重新选择');
        picks.push(p);
        if(single||(['distance','angle'].includes(kind)&&picks.length===2)) finishMeasurement();
        else {
            result('已选 '+picks.length+' 个特征'+(picks.length>1?' · '+calculate({kind:'path',points:picks}):''));
            requestDraw();
        }
    }
    function refreshRecords() {
        $('records').replaceChildren();
        for(const record of records) {
            const row=element('div',$('records'));row.className='record';
            const visible=element('input',row);visible.type='checkbox';visible.checked=record.visible;
            visible.onchange=()=>{record.visible=visible.checked;requestDraw();};
            element('span',row,calculate(record));
            const remove=element('button',row,'×');remove.setAttribute('aria-label','删除测量');
            remove.onclick=()=>{records=records.filter(r=>r!==record);result('');refreshRecords();requestDraw();};
        }
    }
    $('kind').onchange=()=>{picks=[];result('');measurementControls();requestDraw();};
    $('finish').onclick=finishMeasurement;
    $('backPoint').onclick=()=>{picks.pop();result(picks.length?'已选 '+picks.length+' 个特征':'');requestDraw();};
    $('clear').onclick=()=>{records=[];picks=[];result('');refreshRecords();requestDraw();};
    function drawMarks(c,cut) {
        const marks=$('marks');
        marks.replaceChildren();
        if($('annotations').checked) for(const pmi of model.pmi||[]) {
            const owner=pmi.verified&&pmi.owners.length===1?nodeMap.get(pmi.owners[0]):null;
            if(owner&&!owner.visible) continue;
            if(!owner && (pmi.owners.length?pmi.owners.map(id=>nodeMap.get(id)):leaves).some(n=>
                !n?.visible||n.matrix.some((x,i)=>Math.abs(x-(n.originalMatrix||n.initial)[i])>1e-7))) continue;
            const position=v=>project(owner?point(owner.matrix,v):v,c);
            const pen='#85431b';
            for(const line of pmi.lines) svg(marks,'polyline',{points:line.map(position).join(' '),stroke:pen,fill:'none'});
            let triangles='';
            for(let j=0;j+2<pmi.triangles.length;j+=3) triangles+='M'+pmi.triangles.slice(j,j+3).map(position).join('L')+'Z';
            if(triangles) svg(marks,'path',{d:triangles,fill:pen});
            if(pmi.position&&pmi.label) {
                const [x,y]=position(pmi.position);
                svg(marks,'text',{x,y,fill:pen},pmi.label);
            }
        }
        const occupied=[];
        for(const record of records.concat([{points:picks,visible:true}])) {
            if(!record.visible||!record.points.length||record.points.some(p=>!nodeMap.get(p.id).visible)) continue;
            const world=record.points.map(p=>worldPick(p).p);
            if(world.some(v=>clipped(v,cut))) continue;
            const points=world.map(v=>project(v,c));
            svg(marks,'polyline',{points:points.join(' '),fill:'none',stroke:'#d64f18','stroke-width':2});
            for(const [cx,cy] of points) svg(marks,'circle',{cx,cy,r:4,fill:'#e85e26',stroke:'white','stroke-width':2});
            if(record.kind) {
                const [x,y]=points.at(-1);
                const label=svg(marks,'text',{x:x+6,y:y-9,'font-size':12,fill:'#923314',stroke:'white','stroke-width':3,'paint-order':'stroke'},calculate(record));
                const width=label.getComputedTextLength();
                const left=Math.max(4,Math.min(x+6,c.width-width-5));
                let line=Math.max(17,Math.min(y-9,c.height-6));
                const step=line<c.height/2?18:-18;
                while(occupied.some(box=>box.x<left+width&&box.right>left&&Math.abs(line-box.y)<16)) line+=step;
                if(line<14||line>c.height) label.remove();
                else {
                    occupied.push({x:left,right:left+width,y:line});
                    label.setAttribute('x',left);label.setAttribute('y',line);
                }
            }
        }
    }
    function groupBom() {
        const groups=new Map();
        for(const n of leaves) if(n.visible) {
            if(!groups.has(n.mesh)) groups.set(n.mesh,[]);
            groups.get(n.mesh).push(n);
        }
        return groups;
    }
    const mass=p=>p.validSolid&&p.density>0&&p.volume>0?p.volume*p.density*1e-9:null;
    const source=(p,key)=>p[key+'Source']==='step'?'文件':p[key]?'人工输入':'未提供';
    function showProperties() {
        if(pane!=='properties') return;
        const panel=$('propertyList');
        panel.replaceChildren();
        const targets=selectedLeaves();
        if(targets.length===1) {
            const n=targets[0], p=meshes[n.mesh].props;
            const list=element('dl',panel);
            function field(label,value) {
                element('dt',list,label);element('dd',list,value);
            }
            field('名称',n.name);
            field('编号',p.number||'—');
            field('尺寸 mm',p.bbox?.map(num).join(' × ')||'—');
            field('面积 mm²',num(p.area));
            field('体积 mm³',num(p.volume));
            field('质量 kg',mass(p)!=null?Number(mass(p).toPrecision(7)).toString():'—');
            field('质心 mm',p.centroid?point(n.applied,p.centroid).map(num).join(', '):'—');
            field('位置 mm',column(n.applied,3).map(num).join(', '));
            for(const [key,label] of [['material','材料'],['density','密度 kg/m³']]) {
                const row=element('label',panel,label+' · '+source(p,key));
                const input=element('input',row);
                input.id=key;input.value=p[key]??'';input.placeholder='双击或输入补填';
                input.readOnly=p[key+'Source']==='step';
                if(key==='density') {input.type='number';input.step='any';input.min='0';}
                input.onchange=()=>{
                    const value=input.value.trim();
                    if(key==='density'&&(input.validity.badInput||value&&!(Number(value)>0&&Number.isFinite(Number(value))))) {
                        input.value=p[key]??'';notify('密度须为大于零的有限数值');return;
                    }
                    p[key]=key==='density'?(value?Number(value):null):value;
                    showProperties();notify('已同步同一零件定义的全部实例');
                };
            }
        } else element('p',panel,targets.length?'已选 '+targets.length+' 个实例':'选择单个零件查看属性和补填材料。');
        const bom=$('bom');bom.replaceChildren();
        const groups=groupBom();
        $('excel').disabled=!groups.size;
        for(const [i,items] of groups) {
            const row=element('button',bom,meshes[i].props.name||items[0].name);
            element('span',row,'× '+items.length);
            row.onclick=()=>select(items[0]);
        }
        element('p',bom,groups.size+' 种零件 · '+leaves.filter(n=>n.visible).length+' 个可见实例');
    }
    $('diagnostics').textContent=(model.diagnostics||[]).join('\n')||'无导入异常记录';
    for(const item of model.pmi||[]) {
        const details=element('details',$('pmi'));
        element('summary',details,(item.name||item.kind)+' · '+item.status);
        element('p',details,[item.text,item.reason,...item.owners.map(id=>nodeMap.get(id)?.name)].filter(Boolean).join('\n'));
    }
    if(!model.pmi?.length) element('p',$('pmi'),'当前模型范围内无标注。');
    function download(blob,name) {
        const link=element('a',document.body), url=URL.createObjectURL(blob);
        link.href=url;link.download=name;
        link.click();link.remove();
        setTimeout(()=>URL.revokeObjectURL(url),60000);
    }
    $('exportBom').onclick=$('excel').onclick=()=>{
        const groups=groupBom();
        if(!groups.size) return notify('请先显示需要导出的零件');
        const rows=[['定义','名称','编号','数量','材料','材料来源','密度 kg/m³','密度来源','面积 mm²','体积 mm³','单件 kg','合计 kg']];
        for(const [id,items] of groups) {
            const p=meshes[id].props;
            rows.push([id,p.name||items[0].name,p.number,items.length,p.material,source(p,'material'),p.density,
                source(p,'density'),p.area,p.volume,mass(p),mass(p)==null?null:mass(p)*items.length]);
        }
        const tree=[['实例','父实例','名称','类型','定义','层级路径']];
        const placements=[['实例','名称','X mm','Y mm','Z mm','R11','R12','R13','R21','R22','R23','R31','R32','R33']];
        function visit(n,path) {
            if(!n.checkbox.checked&&!n.checkbox.indeterminate) return;
            path=path.concat(n.name);
            tree.push([n.id,n.parent,n.name,isLeaf(n)?'零件':'装配',n.mesh,path.join(' / ')]);
            if(isLeaf(n)) placements.push([n.id,n.name,...column(n.applied,3),...[0,4,8,1,5,9,2,6,10].map(i=>n.applied[i])]);
            for(const child of n.children) visit(child,path);
        }
        for(const n of roots) visit(n,[]);
        const diagnostics=[['导出范围','当前可见实例'],['单位',model.units||'mm'],...(model.diagnostics||[]).map(s=>['诊断',s])];
        download(engineeringWorkbook([['零件汇总',rows],['装配层级',tree],['实例位置',placements],['导入诊断',diagnostics]]),model.title+'_BOM.xlsx');
    };
    if(model.attachments?.pdf&&model.attachments?.dxf) {
        $('attachments').hidden=false;
        async function openDrawing(key,button,preview=false) {
            // Reserve the tab during the actual gesture, before asynchronous decompression.
            const tab=preview?window.open('about:blank','_blank'):null;
            if(preview&&!tab) return notify('浏览器已阻止新窗口，请允许弹窗或选择下载 PDF。');
            if(tab) tab.opener=null;
            button.disabled=true;
            notify('正在读取 '+key.toUpperCase()+' 图纸…');
            try {
                const type=key==='pdf'?'application/pdf':'application/dxf';
                const blob=await reviewCodec.attachment(model.attachments[key],type);
                if(tab) {
                    const url=URL.createObjectURL(blob);
                    tab.location.replace(url);
                    setTimeout(()=>URL.revokeObjectURL(url),120000);
                } else download(blob,model.title+'.'+key);
                updateStatus();
            } catch(err) {
                tab?.close();
                notify('图纸读取失败。'+err.message);
            } finally {
                button.disabled=false;
            }
        }
        $('pdf').onclick=()=>openDrawing('pdf',$('pdf'),true);
        $('pdfSave').onclick=()=>openDrawing('pdf',$('pdfSave'));
        $('dxf').onclick=()=>openDrawing('dxf',$('dxf'));
    }
    $('save').onclick=()=>{
        const state={camera:{az,el,center,scale,view:$('view').value},instances:{},materials:{},records,settings:{},plane:pickedPlane,sectionCenter};
        for(const id of options) state.settings[id]=$(id)[setting(id)];
        for(const n of leaves) {
            const {visible,tint,edits,applied,grab,opacity}=n;
            state.instances[n.id]={visible,tint,edits,applied,grab,opacity};
        }
        meshes.forEach(({props:p},i)=>{state.materials[i]={material:p.material,density:p.density};});
        const review=$('review').cloneNode(false);
        review.textContent=JSON.stringify(state).replaceAll('<','\\u003c');
        const html=['<!doctype html><html lang="zh-CN">',document.head.outerHTML,'<body>',
            $('shell').outerHTML,$('model').outerHTML,review.outerHTML,$('codec').outerHTML,
            $('workbook').outerHTML,$('viewer').outerHTML,'</body></html>'];
        download(new Blob(html,{type:'text/html;charset=utf-8'}),model.title+'_审阅.html');
    };
    function clickModel(e) {
        const hit=pick(e);
        if(pane==='measurement') return measureHit(hit);
        if(pane==='sectionPanel'&&$('plane').value==='picked') {
            if(hit?.surface?.kind!=='plane') return notify('请选择平面');
            pickedPlane={id:hit.node.id,axis:hit.surface.axis,local:hit.surface.point};
            $('clipping').checked=true;
            $('planeHint').textContent='已选择 '+hit.node.name+' · 面 '+hit.face;
            requestDraw();return;
        }
        faceHit=hit;
        select(hit?.node,e.metaKey||e.ctrlKey);
        if(hit?.face&&pane==='display'&&$('colorMode').value==='face') notify(hit.node.name+' · 面 '+hit.face);
    }
    let drag=null;
    function finishDrag() {
        const gesture=drag;
        drag=null;
        if(gesture?.surface.hasPointerCapture(gesture.id)) gesture.surface.releasePointerCapture(gesture.id);
        canvas.style.cursor=grab?'grab':'';
    }
    function startDrag(e) {
        if(drag||e.button>2) return;
        const surface=e.currentTarget;
        const cubeView=surface===$('cube')?e.target.dataset.view:null;
        surface.setPointerCapture(e.pointerId);
        const pan=e.button!==0||e.shiftKey;
        const placing=grab&&!pan&&!cubeView;
        drag={id:e.pointerId,surface,cubeView,x:e.clientX,y:e.clientY,moved:false,pan,placing,button:e.button};
        if(placing) {
            const hit=pick(e);
            select(hit?.node);
            if(!hit) return;
            // The picked surface point, not the bounding-box centre, defines
            // the screen-parallel drag plane (also in perspective).
            const n=hit.node, c=camera(), [x,y,z]=c.axes;
            const depth=dot(sub(point(n.matrix,hit.local),center),z);
            const factor=2*scale/c.height*(1-c.perspective*depth);
            drag.part={n,start:n.grab,right:mult(x,factor),up:mult(y,factor)};
        }
    }
    function moveDrag(e) {
        if(drag?.id!==e.pointerId) return;
        const dx=e.clientX-drag.x,dy=e.clientY-drag.y;
        if(!(dx||dy)||(!drag.moved&&Math.abs(dx)+Math.abs(dy)<=4)) return;
        drag.moved=true;
        if(drag.placing) {
            if(!drag.part) return;
            const {n,start,right,up}=drag.part;
            if(!n.visible) return finishDrag();
            n.grab=add(start,add(mult(right,dx),mult(up,-dy)));
            canvas.style.cursor='grabbing';
            updateBounds(n);
        } else if(drag.pan) {
            const [x,y]=basis();
            const delta=mult(add(mult(x,dx),mult(y,-dy)),2*scale/canvas.clientHeight);
            center=sub(center,delta);
        } else {
            az-=dx*.009;el=Math.max(-pi/2,Math.min(pi/2,el+dy*.009));
            $('view').value='custom';
        }
        if(!drag.placing) {drag.x=e.clientX;drag.y=e.clientY;}
        requestDraw();
    }
    function endDrag(e) {
        if(drag?.id!==e.pointerId) return;
        moveDrag(e);
        if(!drag) return;
        const {moved,button,pan,placing,cubeView}=drag;
        finishDrag();
        if(moved||placing) return;
        if(cubeView) {
            if(!pan&&document.elementFromPoint(e.clientX,e.clientY)?.dataset.view===cubeView) align(cubeView);
        } else if(button===2) context(pick(e)?.node,e);
        else if(!pan) clickModel(e);
    }
    for(const surface of [canvas,$('cube')]) {
        surface.oncontextmenu=e=>e.preventDefault();
        surface.addEventListener('pointerdown',startDrag);
        surface.addEventListener('pointermove',moveDrag);
        surface.addEventListener('pointerup',endDrag);
        for(const type of ['pointercancel','lostpointercapture']) surface.addEventListener(type,e=>{
            if(drag?.id===e.pointerId) finishDrag();
        });
    }
    window.addEventListener('blur',finishDrag);
    document.addEventListener('visibilitychange',finishDrag);
    canvas.ondblclick=()=>{if(!drag&&!isPicking(pane)) fit();};
    $('reset').onclick=()=>{
        setGrab(false);
        for(const n of leaves) n.visible=true;
        $('clipping').checked=false;$('explode').value=0;
        $('projection').value='ortho';
        for(const n of leaves) n.grab=origin;
        picks=[];result('');openPane('');select(null);explode();updateVisibility();align('iso');
    };
    document.addEventListener('keydown',e=>{
        if(e.key==='Escape') {
            if(!$('menu').hidden) $('menu').hidden=true;
            else if(picks.length) {picks=[];result('');requestDraw();}
            else if(viewportOnly) leaveFullscreen();
            else openPane('');
        } else if(e.key.toLowerCase()==='f'&&!e.ctrlKey&&!e.metaKey&&!e.altKey&&!e.target.matches('input,select')) fit();
    });
    canvas.addEventListener('wheel',e=>{
        e.preventDefault();
        if(drag?.placing) return;
        const delta=e.deltaY*(e.deltaMode===1?16:e.deltaMode===2?canvas.clientHeight:1);
        scale=Math.max(radius*1.e-7,Math.min(radius*1.e3,scale*Math.exp(Math.max(-1,Math.min(1,delta*.0015)))));
        requestDraw();
    },{passive:false});
    new ResizeObserver(()=>{finishDrag();requestDraw();}).observe(canvas);
    syncHistory();explode();updateVisibility();refreshRecords();
    if(saved.camera) {
        ({az,el,center,scale}=saved.camera);
        $('view').value=saved.camera.view;
    } else fit();
    loading('绘制首帧',96);
    requestDraw();
    await new Promise(resolve=>requestAnimationFrame(resolve));
    if(gl.isContextLost()) throw Error('图形上下文已丢失。');
    loading('模型已载入',100);
} catch(err) {
    $('error').textContent='模型未能显示。'+(err?.message||String(err));
    $('error').hidden=false;$('status').textContent='载入失败';
} finally {
    $('loading').hidden=true;
    for(const region of controls) region.inert=false;
}
})();
