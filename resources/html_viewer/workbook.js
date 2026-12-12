'use strict';
// A small, offline OOXML writer. Inline strings also keep user-supplied
// part names literal even when a spreadsheet would treat them as formulas.
function engineeringWorkbook(tables) {
    const xml = text => String(text).replace(/[\x00-\x08\x0b\x0c\x0e-\x1f]/g,'')
        .replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;');
    const ns = 'http://schemas.openxmlformats.org/';
    const office = ns+'officeDocument/2006/relationships';
    const sheet = ns+'spreadsheetml/2006/main';
    const mime = 'application/vnd.openxmlformats-officedocument.spreadsheetml.';
    const files = new Map();
    function relationships(items) {
        return '<Relationships xmlns="'+ns+'package/2006/relationships">'+items.map(([kind,target],i)=>
            '<Relationship Id="rId'+(i+1)+'" Type="'+office+'/'+kind+'" Target="'+target+'"/>').join('')+'</Relationships>';
    }
    files.set('_rels/.rels',relationships([['officeDocument','xl/workbook.xml']]));
    const parts = tables.map((_,i)=>'worksheets/sheet'+(i+1)+'.xml');
    files.set('xl/_rels/workbook.xml.rels',relationships(parts.map(path=>['worksheet',path])));
    files.set('[Content_Types].xml','<Types xmlns="'+ns+'package/2006/content-types">'+
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'+
        '<Default Extension="xml" ContentType="application/xml"/>'+
        '<Override PartName="/xl/workbook.xml" ContentType="'+mime+'sheet.main+xml"/>'+
        parts.map(path=>'<Override PartName="/xl/'+path+'" ContentType="'+mime+'worksheet+xml"/>').join('')+'</Types>');
    files.set('xl/workbook.xml','<workbook xmlns="'+sheet+'" xmlns:r="'+office+'"><sheets>'+
        tables.map(([title],i)=>'<sheet name="'+xml(title)+'" sheetId="'+(i+1)+'" r:id="rId'+(i+1)+'"/>').join('')+'</sheets></workbook>');
    tables.forEach(([,rows],index)=>{
        const data = rows.map((row,i)=>{
            const cells = row.map((v,j)=>{
                const ref=String.fromCharCode(65+j)+(i+1);
                if (Number.isFinite(v)) return '<c r="'+ref+'"><v>'+v+'</v></c>';
                return '<c r="'+ref+'" t="inlineStr"><is><t xml:space="preserve">'+xml(v??'')+'</t></is></c>';
            });
            return '<row r="'+(i+1)+'">'+cells.join('')+'</row>';
        });
        files.set('xl/'+parts[index],'<worksheet xmlns="'+sheet+'"><sheetViews><sheetView workbookViewId="0">'+
            '<pane ySplit="1" topLeftCell="A2" state="frozen"/></sheetView></sheetViews>'+
            '<cols><col min="1" max="'+rows[0].length+'" width="22" customWidth="1"/></cols><sheetData>'+
            data.join('')+'</sheetData></worksheet>');
    });
    // ZIP, stored entries. All member names are ASCII, contents are UTF-8.
    const encoder = new TextEncoder(), entries=[], directory=[];
    const crcTable = Uint32Array.from({length:256},(_,value)=>{
        for (let bit=0;bit<8;++bit) value=(value>>>1)^((value&1)?0xedb88320:0);
        return value;
    });
    function fields(...values) {
        const bytes=new Uint8Array(values.length*2);
        const view=new DataView(bytes.buffer);
        values.forEach((v,i)=>view.setUint16(2*i,v,true));
        return bytes;
    }
    let offset=0, directorySize=0;
    for (const [path,text] of files) {
        const name=encoder.encode(path), data=encoder.encode(text);
        let crc=0xffffffff;
        for (const byte of data) crc=crcTable[(crc^byte)&255]^(crc>>>8);
        crc^=0xffffffff;
        const size=data.length;
        const common=fields(20,0,0,0,33,crc,crc>>>16,size,size>>>16,size,size>>>16,name.length,0);
        entries.push(fields(0x4b50,0x0403),common,name,data);
        directory.push(fields(0x4b50,0x0201,20),common,fields(0,0,0,0,0,offset,offset>>>16),name);
        offset+=30+name.length+size;
        directorySize+=46+name.length;
    }
    return new Blob([...entries,...directory,fields(0x4b50,0x0605,0,0,files.size,files.size,
        directorySize,directorySize>>>16,offset,offset>>>16,0)],{type:mime+'sheet'});
}
