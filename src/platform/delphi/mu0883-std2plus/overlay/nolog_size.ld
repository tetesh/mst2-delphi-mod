SECTIONS {
 .text 0x800a40ac : { *(.entry) *(.text*) *(.rodata*) *(.attempt) }
 /DISCARD/ : { *(.comment*) *(.ARM.exidx*) *(.ARM.attributes*) }
}

original_80132725 = 0x80132855;
original_800ed7b9 = 0x800ed8f1;
original_800e8829 = 0x800e8961;
original_8012b529 = 0x8012b659;
original_800ffdef = 0x800fff27;
original_800ffd31 = 0x800ffe69;
original_80103597 = 0x801036cf;
original_801035b7 = 0x801036ef;
original_800f87a1 = 0x800f88d9;
original_800f85ff = 0x800f8737;
original_801255b5 = 0x801256e5;
original_800f85b9 = 0x800f86f1;
original_800ccf0f = 0x800cd043;
original_800a3f73 = 0x800a409b;
original_800a3f79 = 0x800a40a1;
original_80103607 = 0x8010373f;
original_8010363f = 0x80103777;
original_801036c1 = 0x801037f9;
original_8008de1d = 0x8008df45;

ASSERT(SIZEOF(.text)<=452, "in-place Fn3 range exceeded")
ASSERT(attempted>=0x800a40ac && attempted+4<=0x800a4270, "attempt word outside owned range")
