// pokey.h - the extra sound chip in some 7800 cartridges (pokey.c)
extern int pokeyOn;
extern u32 pokeyWrites, pokeyHeard;
void pokeyInit(void);
void pokeyUpdate(void);                             // once a frame
void pokeyWrite(u32 a, u32 v);
u32 pokeyRead(u32 a);
