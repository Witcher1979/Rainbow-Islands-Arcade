"""uPD7810 disassembler (own table) - used to study the C-Chip programs."""
import sys
R8=['V','A','B','C','D','E','H','L']
RPX=['?','(BC)','(DE)','(HL)','(DE+)','(HL+)','(DE-)','(HL-)']
ALU60=['?','ANA','XRA','ORA','ADDNC','GTA','SUBNB','LTA','ADD','?','ADC','?','SUB','NEA','SBB','EQA']
ALU_X=['?','ANAX','XRAX','ORAX','ADDNCX','GTAX','SUBNBX','LTAX','ADDX','ONAX','ADCX','OFFAX','SUBX','NEAX','SBBX','EQAX']
ALUI=['MVI','ANI','XRI','ORI','ADINC','GTI','SUINB','LTI','ADI','ONI','ACI','OFFI','SUI','NEI','SBI','EQI']
SPR64=['PA','PB','PC','PD','?','PF','MKH','MKL']
SPR64H={0:'ANM',1:'SMH',3:'EOM',5:'TMM'}
SKF=['NMI','FT0','FT1','F1','F2','FE0','FE1','FEIN','FAD','FSR','FST','ER','OV']
def dis(m,pc):
    """returns (length, text, targets)"""
    b=lambda k: m[(pc+k)&0xffff]
    w=lambda k: b(k)|b(k+1)<<8
    op=b(0); t=[]
    simple={0:'NOP',0x10:'EXA',0x11:'EXX',0x21:'JB',0x31:'BLOCK',0x50:'EXH',0x61:'DAA',0x62:'RETI',0x72:'SOFTI',
            0xa8:'INX EA',0xa9:'DCX EA',0xaa:'EI',0xb8:'RET',0xb9:'RETS',0xba:'DI',0x02:'INX SP',0x03:'DCX SP',
            0x12:'INX BC',0x13:'DCX BC',0x22:'INX DE',0x23:'DCX DE',0x32:'INX HL',0x33:'DCX HL'}
    if op in simple: return 1,simple[op],([] if op not in (0x62,0xb8,0xb9,0x21) else ['end'])
    if op in (1,0x20,0x30,0x63): return 2,{1:'LDAW',0x20:'INRW',0x30:'DCRW',0x63:'STAW'}[op]+' %02x'%b(1),[]
    if op in (4,0x14,0x24,0x34,0x44): return 3,'LXI %s,%04x'%({4:'SP',0x14:'BC',0x24:'DE',0x34:'HL',0x44:'EA'}[op],w(1)),[]
    wimm={5:'ANIW',0x15:'ORIW',0x25:'GTIW',0x35:'LTIW',0x45:'ONIW',0x55:'OFFIW',0x65:'NEIW',0x71:'MVIW',0x75:'EQIW'}
    if op in wimm: return 3,'%s %02x,%02x'%(wimm[op],b(1),b(2)),[]
    aimm={7:'ANI',0x16:'XRI',0x17:'ORI',0x26:'ADINC',0x27:'GTI',0x36:'SUINB',0x37:'LTI',0x46:'ADI',0x47:'ONI',0x56:'ACI',0x57:'OFFI',0x66:'SUI',0x67:'NEI',0x76:'SBI',0x77:'EQI'}
    if op in aimm: return 2,'%s A,%02x'%(aimm[op],b(1)),[]
    if 8<=op<=0xf: return 1,'MOV A,%s'%['EAH','EAL','B','C','D','E','H','L'][op-8],[]
    if 0x18<=op<=0x1f: return 1,'MOV %s,A'%['EAH','EAL','B','C','D','E','H','L'][op-0x18],[]
    if 0x29<=op<=0x2f: return 1,'LDAX '+RPX[op-0x28],[]
    if 0x39<=op<=0x3f: return 1,'STAX '+RPX[op-0x38],[]
    if op==0x40: return 3,'CALL %04x'%w(1),[w(1)]
    if op in (0x41,0x42,0x43): return 1,'INR '+'ABC'[op-0x41],[]
    if op in (0x51,0x52,0x53): return 1,'DCR '+'ABC'[op-0x51],[]
    if op in (0x49,0x4a,0x4b): return 2,'MVIX %s,%02x'%(['BC','DE','HL'][op-0x49],b(1)),[]
    if op in (0x4e,0x4f): d=b(1)-(256 if op==0x4f else 0); tg=(pc+2+d)&0xffff; return 2,'JRE %04x'%tg,[tg]
    if op==0x54: return 3,'JMP %04x'%w(1),[w(1),'end']
    if 0x58<=op<=0x5f: return 2,'BIT %d,%02x'%(op-0x58,b(1)),[]
    if 0x68<=op<=0x6f: return 2,'MVI %s,%02x'%(R8[op-0x68],b(1)),[]
    if 0x78<=op<=0x7f: tg=0x800+((op&7)<<8|b(1)); return 2,'CALF %04x'%tg,[tg]
    if 0x80<=op<=0x9f: v=0x80+2*(op&0x1f); tg=m[v]|m[v+1]<<8; return 1,'CALT %02x (%04x)'%(v,tg),[tg]
    if 0xa0<=op<=0xa4: return 1,'POP '+['VA','BC','DE','HL','EA'][op-0xa0],[]
    if 0xb0<=op<=0xb4: return 1,'PUSH '+['VA','BC','DE','HL','EA'][op-0xb0],[]
    if 0xa5<=op<=0xa7: return 1,'DMOV EA,'+['BC','DE','HL'][op-0xa5],[]
    if 0xb5<=op<=0xb7: return 1,'DMOV %s,EA'%['BC','DE','HL'][op-0xb5],[]
    if op in (0xab,0xaf,0xbb,0xbf): return 2,'%s (%s+%02x)'%('LDAX' if op<0xb0 else 'STAX','DE' if op&4==0 else 'HL',b(1)),[]
    if op in (0xac,0xad,0xae,0xbc,0xbd,0xbe): return 1,'%s (HL+%s)'%('LDAX' if op<0xb0 else 'STAX',['A','B','EA'][(op&3)-0]),[]
    if op>=0xc0: d=op&0x3f; d=d-64 if d&0x20 else d; tg=(pc+1+d)&0xffff; return 1,'JR %04x'%tg,[tg]
    if op==0x48:
        o=b(1); n={0x2a:'CLC',0x2b:'STC',0x28:'JEA',0x29:'CALB',0x38:'RLD',0x39:'RRD',0x3a:'NEGA',0x3b:'HLT',0xa0:'DSLR EA',0xa4:'DSLL EA',0xa8:'TABLE',0xb0:'DRLR EA',0xb4:'DRLL EA',0xbb:'STOP'}
        if o in n: return 2,n[o],(['end'] if o==0x28 else [])
        for base,name in ((1,'SLRC'),(5,'SLLC'),(0x21,'SLR'),(0x25,'SLL'),(0x31,'RLR'),(0x35,'RLL'),(0x2d,'MUL'),(0x3d,'DIV')):
            if base<=o<base+3: return 2,'%s %s'%(name,'ABC'[o-base]),[]
        if o in (8,0xa,0xb,0xc): return 2,'SK '+{8:'NV',0xa:'CY',0xb:'HC',0xc:'Z'}[o],[]
        if o in (0x18,0x1a,0x1b,0x1c): return 2,'SKN '+{0x18:'NV',0x1a:'CY',0x1b:'HC',0x1c:'Z'}[o],[]
        if 0x40<=o<=0x4c: return 2,'SKIT '+SKF[o-0x40],[]
        if 0x60<=o<=0x6c: return 2,'SKNIT '+SKF[o-0x60],[]
        if 0x50<=o<=0x54: return 2,'SKIT '+['AN4','AN5','AN6','AN7','SB'][o-0x50],[]
        if 0x70<=o<=0x74: return 2,'SKNIT '+['AN4','AN5','AN6','AN7','SB'][o-0x70],[]
        if 0x82<=o<=0x85 or 0x92<=o<=0x95: return 2,('LDEAX ' if o<0x90 else 'STEAX ')+['(DE)','(HL)','(DE++)','(HL++)'][(o&0xf)-2],[]
        if o in (0x8b,0x8f,0x9b,0x9f): return 3,('LDEAX' if o<0x90 else 'STEAX')+' (%s+%02x)'%('DE' if o&4==0 else 'HL',b(2)),[]
        if o in (0x8c,0x8d,0x8e,0x9c,0x9d,0x9e): return 2,('LDEAX' if o<0x90 else 'STEAX')+' (HL+%s)'%['A','B','EA'][(o&3)],[]
        if o in (0xc0,0xc1,0xd2,0xd3): return 2,{0xc0:'DMOV EA,ECNT',0xc1:'DMOV EA,ECPT',0xd2:'DMOV ETM0,EA',0xd3:'DMOV ETM1,EA'}[o],[]
        return 2,'??48 %02x'%o,[]
    if op==0x4c:
        o=b(1); n={0xc0:'PA',0xc1:'PB',0xc2:'PC',0xc3:'PD',0xc5:'PF',0xc6:'MKH',0xc7:'MKL',0xc8:'ANM',0xc9:'SMH',0xcb:'EOM',0xcd:'TMM',0xd9:'RXB',0xe0:'CR0',0xe1:'CR1',0xe2:'CR2',0xe3:'CR3'}
        return 2,('MOV A,'+n[o]) if o in n else '??4C %02x'%o,[]
    if op==0x4d:
        o=b(1); n={0xc0:'PA',0xc1:'PB',0xc2:'PC',0xc3:'PD',0xc5:'PF',0xc6:'MKH',0xc7:'MKL',0xc8:'ANM',0xc9:'SMH',0xca:'SML',0xcb:'EOM',0xcc:'ETMM',0xcd:'TMM',0xd0:'MM',0xd1:'MCC',0xd2:'MA',0xd3:'MB',0xd4:'MC',0xd7:'MF',0xd8:'TXB',0xda:'TM0',0xdb:'TM1',0xe8:'ZCM'}
        return 2,('MOV %s,A'%n[o]) if o in n else '??4D %02x'%o,[]
    if op==0x60:
        o=b(1); name=ALU60[(o>>3)&15] if o<0x80 else ['?','ANA','XRA','ORA','ADDNC','GTA','SUBNB','LTA','ADD','ONA','ADC','OFFA','SUB','NEA','SBB','EQA'][(o>>3)&15]
        r=R8[o&7]; return 2,('%s %s,A'%(name,r)) if o<0x80 else ('%s A,%s'%(name,r)),[]
    if op==0x64:
        o=b(1)
        if o<0x80: return 3,'%s %s,%02x'%(ALUI[o>>3],SPR64[o&7],b(2)),[]
        return 3,'%s %s,%02x'%(ALUI[(o>>3)&15],SPR64H.get(o&7,'?'),b(2)),[]
    if op==0x70:
        o=b(1)
        n={0x0e:'SSPD',0x0f:'LSPD',0x1e:'SBCD',0x1f:'LBCD',0x2e:'SDED',0x2f:'LDED',0x3e:'SHLD',0x3f:'LHLD'}
        if o in n: return 4,'%s %04x'%(n[o],b(2)|b(3)<<8),[]
        if 0x68<=o<=0x6f: return 4,'MOV %s,(%04x)'%(R8[o-0x68],b(2)|b(3)<<8),[]
        if 0x78<=o<=0x7f: return 4,'MOV (%04x),%s'%(b(2)|b(3)<<8,R8[o-0x78]),[]
        if 0x40<=o<=0x43: return 2,'EADD EA,'+R8[o-0x40],[]
        if 0x60<=o<=0x63: return 2,'ESUB EA,'+R8[o-0x60],[]
        if o>=0x89 and (o&7): return 2,'%s %s'%(ALU_X[(o>>3)&15],RPX[o&7]),[]
        return 2,'??70 %02x'%o,[]
    if op==0x74:
        o=b(1)
        if 8<=o<0x80: return 3,'%s %s,%02x'%(ALUI[o>>3],R8[o&7],b(2)),[]
        names=['?','ANA','XRA','ORA','ADDNC','GTA','SUBNB','LTA','ADD','ONA','ADC','OFFA','SUB','NEA','SBB','EQA']
        dn=['?','DAN','DXR','DOR','DADDNC','DGT','DSUBNB','DLT','DADD','DON','DADC','DOFF','DSUB','DNE','DSBB','DEQ']
        if o>=0x80 and (o&7)==0: return 3,'%sW %02x'%(names[(o>>3)&15],b(2)),[]
        if o>=0x80 and (o&7)>=5: return 2,'%s EA,%s'%(dn[(o>>3)&15],['BC','DE','HL'][(o&7)-5]),[]
        return 2,'??74 %02x'%o,[]
    return 1,'??%02x'%op,[]

def trace(m, entries):
    seen={}; todo=list(entries)
    while todo:
        pc=todo.pop()
        while pc not in seen and 0<=pc<0x10000:
            n,txt,tg=dis(m,pc); seen[pc]=(n,txt)
            for t in tg:
                if t!='end' and t not in seen: todo.append(t)
            if 'end' in tg or txt.startswith('??'): break
            pc=(pc+n)&0xffff
    return seen

if __name__=='__main__':
    m=bytearray(0x10000)
    bios=open(sys.argv[1],'rb').read(); ep=open(sys.argv[2],'rb').read()
    m[0:len(bios)]=bios; m[0x2000:0x2000+len(ep)]=ep
    ents=[0,4,8,0x10,0x18,0x20,0x28,0x60]
    seen=trace(m,ents)
    out=[]
    for a in sorted(seen):
        n,t=seen[a]; out.append('%04x  %-10s %s'%(a,m[a:a+n].hex(),t))
    open(sys.argv[3],'w').write('\n'.join(out))
    bad=[x for x in out if '??' in x]
    print('instructions',len(seen),'unknown',len(bad)); print('\n'.join(bad[:20]))
