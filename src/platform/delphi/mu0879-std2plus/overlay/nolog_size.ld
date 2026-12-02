SECTIONS {
 .text 0x800a3f84 : { *(.entry) *(.text*) *(.rodata*) *(.attempt) }
 /DISCARD/ : { *(.comment*) *(.ARM.exidx*) *(.ARM.attributes*) }
}

original_80132725 = 0x80132725;
original_800ed7b9 = 0x800ed7b9;
original_800e8829 = 0x800e8829;
original_8012b529 = 0x8012b529;
original_800ffdef = 0x800ffdef;
original_800ffd31 = 0x800ffd31;
original_80103597 = 0x80103597;
original_801035b7 = 0x801035b7;
original_800f87a1 = 0x800f87a1;
original_800f85ff = 0x800f85ff;
original_801255b5 = 0x801255b5;
original_800f85b9 = 0x800f85b9;
original_800ccf0f = 0x800ccf0f;
original_800a3f73 = 0x800a3f73;
original_800a3f79 = 0x800a3f79;
original_80103607 = 0x80103607;
original_8010363f = 0x8010363f;
original_801036c1 = 0x801036c1;
original_8008de1d = 0x8008de1d;

ASSERT(SIZEOF(.text)<=452, "in-place Fn3 range exceeded")
ASSERT(attempted>=0x800a3f84 && attempted+4<=0x800a4148, "attempt word outside owned range")
