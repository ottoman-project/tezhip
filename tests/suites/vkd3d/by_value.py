#!/usr/bin/env python3
"""by_value.py IN OUT: vkd3d's WIDL-made vkd3d_d3d12.h with struct-returning methods by value.

WIDL writes a C method that returns a structure (ID3D12DescriptorHeap::GetCPUDescriptorHandleForHeapStart,
ID3D12Resource::GetDesc, ...) as MSVC's C++ calls it: the caller passes the result's storage after
`This` and the method returns its address. Tezhip implements those methods as DirectX-Headers declares
them for other compilers, returning the structure by value, as clang's C++ calls them (the
Itanium ABI, AAPCS64's result rules). The suites' D3D12 runners (X4, X5) compile vkd3d's tests over
this copy, whose C vtable entries and C inline wrappers return by value; the C++ declarations are
left as they are (the tests are C). Every rewrite is counted, and a `__ret` left in a C section is an
error."""
import re
import sys

source, target = sys.argv[1], sys.argv[2]
text = open(source).read()

# Vtable entries: `T * (STDMETHODCALLTYPE *Name)(\n  I *This,\n  T *__ret[,\n  params...]);` (WIDL puts
# the result's storage right after This, as MSVC passes it).
entry = re.compile(r'(?P<type>\w+) \* \(STDMETHODCALLTYPE \*(?P<name>\w+)\)\(\n(?P<indent>\s+)(?P<iface>\w+) \*This,\n\s+(?P=type) \*__ret(?P<tail>,|\);)')
text, entries = entry.subn(r'\g<type> (STDMETHODCALLTYPE *\g<name>)(\n\g<indent>\g<iface> *This\g<tail>', text)

# Inline wrappers: `    T __ret;\n    return *This->lpVtbl->Name(This,&__ret[,args]);`
wrapper = re.compile(r'\n    (?P<type>\w+) __ret;\n    return \*This->lpVtbl->(?P<name>\w+)\(This,&__ret(?P<args>,[^;]*?)?\);')
text, wrappers = wrapper.subn(lambda m: f"\n    return This->lpVtbl->{m['name']}(This{m['args'] or ''});", text)

# What remains must be C++: inside `#if defined(__cplusplus) && !defined(CINTERFACE)` before its
# own `#else`, whatever conditionals nest within.
stack, leftover = [], []
for number, line in enumerate(text.splitlines(), 1):
    directive = line.lstrip()
    if directive.startswith('#if'):
        stack.append(directive.startswith('#if defined(__cplusplus) && !defined(CINTERFACE)'))
    elif directive.startswith('#else') and stack:
        stack[-1] = False
    elif directive.startswith('#endif') and stack:
        stack.pop()
    elif '__ret' in line and not any(stack):
        leftover.append(number)
if leftover or entries == 0 or entries != wrappers:
    sys.exit(f'by_value: {entries} entries, {wrappers} wrappers rewritten; C lines still naming __ret: {leftover[:10]}')
open(target, 'w').write(text)
print(f'by_value: {entries} methods return by value')
