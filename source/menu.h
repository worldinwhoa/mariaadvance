// menu.h - the list of games packed into the file (menu.c)
int gamesFind(void);                        // how many games are attached
const u8 *gameHeader(int i);                // "MARIA78G", size (4 bytes), name (36 bytes), then the .a78 file
#define GAME_HEADER 48
int menuRun(int count, int sel);            // shows the list until a game is chosen
