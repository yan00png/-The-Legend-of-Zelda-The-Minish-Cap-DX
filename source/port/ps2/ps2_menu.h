#ifndef PS2_MENU_H
#define PS2_MENU_H
/* Start+Select menu (Resume / Video / Audio / Controls / Debug). The game stays frozen while it is open. */
void MenuRun(void);
void MenuCfgLoad(void); /* apply the saved settings (menu.cfg); call after the memory card is up */
void MenuCfgSave(void);
#endif
