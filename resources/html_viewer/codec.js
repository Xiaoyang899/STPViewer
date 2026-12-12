'use strict';
const reviewCodec=(()=>{
    function bytes(text) {
        if(typeof text!=='string') throw Error('缺少模型数据块。');
        if(Uint8Array.fromBase64) return Uint8Array.fromBase64(text);
        const raw=atob(text), out=new Uint8Array(raw.length);
        for(let i=0;i<raw.length;i++) out[i]=raw.charCodeAt(i);
        return out;
    }

    async function inflate(input,size) {
        if(typeof DecompressionStream!=='function')
            throw Error('此浏览器不支持本地解压，请使用新版 Chrome 或 Safari 打开。');
        const stream=new Blob([input]).stream().pipeThrough(new DecompressionStream('deflate'));
        const reader=stream.getReader(), result=new Uint8Array(size);
        let offset=0;
        for(;;) {
            const {value,done}=await reader.read();
            if(done) break;
            if(value.length>size-offset) {
                await reader.cancel();
                throw Error('解压数据超出声明长度。');
            }
            result.set(value,offset);
            offset+=value.length;
        }
        if(offset!==size) throw Error('压缩数据不完整。');
        return result;
    }

    // Reassemble byte lanes, then undo ZigZag and modulo differences on
    // unsigned bits. Coordinates are reinterpreted as floats only afterwards.
    function restoreWords(data,stride) {
        const count=data.length/(4*stride);
        const words=new Uint32Array(count*stride);
        for(let axis=0;axis<stride;axis++) {
            let previous=0;
            const start=4*axis*count;
            for(let row=0;row<count;row++) {
                const i=start+row;
                const z=data[i]|(data[i+count]<<8)|(data[i+2*count]<<16)|(data[i+3*count]<<24);
                const delta=(z>>>1)^-(z&1);
                previous=(previous+delta)>>>0;
                words[row*stride+axis]=previous;
            }
        }
        return new Uint8Array(words.buffer);
    }

    async function block(entry,stride=0) {
        const {size,codec,data}=entry;
        if(!Number.isSafeInteger(size)||size<0||size>0xffffffff||stride&&size%(4*stride))
            throw Error('模型数据块的长度无效。');
        const input=bytes(data);
        if(codec==='raw') {
            if(input.length!==size) throw Error('原始数据块不完整。');
            return input;
        }
        if(codec!==(stride?'delta'+stride:'deflate')) throw Error('无法识别此数据块的编码。');
        const output=await inflate(input,size);
        return stride?restoreWords(output,stride):output;
    }

    async function mesh(entry,format) {
        if(format==null||format===1) {
            return {...entry,p:new Float32Array(bytes(entry.p).buffer),
                i:new Uint32Array(bytes(entry.i).buffer),
                edgePoints:new Float32Array(bytes(entry.edgePoints||'').buffer)};
        }
        if(format!==2) throw Error('模型版本过新，请使用配套的查看器。');
        const attrs=await block(entry.attributes);
        const item=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(attrs));
        item.p=new Float32Array((await block(entry.p,3)).buffer);
        item.i=new Uint32Array((await block(entry.i,1)).buffer);
        item.edgePoints=new Float32Array((await block(entry.edgePoints,3)).buffer);
        return item;
    }

    async function attachment(entry,type) {
        if(!entry.blocks) return new Blob([bytes(entry.data)],{type});
        const parts=[];
        let total=0;
        for(const piece of entry.blocks) {
            if(piece.size>1048576||total+piece.size>entry.size) throw Error('图纸块长度无效。');
            parts.push(await block(piece));
            total+=piece.size;
        }
        if(!total||total!==entry.size) throw Error('图纸附件不完整。');
        return new Blob(parts,{type});
    }
    return {mesh,attachment};
})();
