import struct
import sys

pe_path = sys.argv[1] if len(sys.argv) > 1 else 'GameAssembly.dll'
with open(pe_path, 'rb') as f:
    f.seek(0x3C)
    pe_offset = struct.unpack('<I', f.read(4))[0]
    f.seek(pe_offset + 4 + 2) # skip sig + machine
    num_sections = struct.unpack('<H', f.read(2))[0]
    f.seek(pe_offset + 4 + 16) # opt header size
    opt_size = struct.unpack('<H', f.read(2))[0]
    
    sec_offset = pe_offset + 4 + 20 + opt_size
    f.seek(sec_offset)
    
    rva = 0xD00D90
    print(f'Looking for RVA 0x{rva:X} across {num_sections} sections:')
    for i in range(num_sections):
        sec_data = f.read(40)
        name = sec_data[:8].decode('ascii', errors='ignore').strip('\x00')
        vsize, vaddr, rsize, raddr, _, _, _, _, chars = struct.unpack('<IIIIIIHHI', sec_data[8:40])
        is_exec = bool(chars & 0x20000000)
        if vaddr <= rva < vaddr + vsize:
            print(f'-> MATCH: {name} (0x{vaddr:X} - 0x{vaddr+vsize:X}), Chars: 0x{chars:X}, Executable: {is_exec}')
        else:
            print(f'   {name:10} (0x{vaddr:X} - 0x{vaddr+vsize:X}), Executable: {is_exec}')
