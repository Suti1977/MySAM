//------------------------------------------------------------------------------
//  Soros (vagy RTT) terminalos altalanos parancsertelmezo
//------------------------------------------------------------------------------
#include "MyCmdLine.h"
#include <stdio.h>
#include <string.h>


//Hibauzenet, ha ismeretlen parancsot kapott.
static char const MyCmdLine_str_unknownCommand[]="Unknown command";
//Hibauzenet, ha tobb vagy kevesebb argumentum szukseges a parancshoz
static char const MyCmdLine_str_argumentsCount[]="Arguments count";
//------------------------------------------------------------------------------
static void MyCmdLine_tokenise(MyCmdLine_t* cmd);
static void MyCmdLine_execute(MyCmdLine_t* cmd);
//------------------------------------------------------------------------------
//parancssor kezdeti inicializalasa
void MyCmdLine_init(MyCmdLine_t* cmd, const MyCmdLine_Config_t* config)
{
    ASSERT(cmd);
    ASSERT(config);
    ASSERT(config->lineBuffer);
    ASSERT(config->lineBufferSize);
    ASSERT((config->historyBufferSize == 0U) || (config->historyBuffer));

    //Modul valtozoinak kezdeti torlese.
    memset(cmd, 0, sizeof(MyCmdLine_t));

    //konfiguracio atvetele
    memcpy(&cmd->configs, config, sizeof (MyCmdLine_Config_t));

    cmd->lineBuffer=config->lineBuffer;
    cmd->lineBufferSize=config->lineBufferSize;

    //Line buffer nullazasa
    memset(cmd->lineBuffer, 0, cmd->lineBufferSize);

    //A modul altal hasznalhato hossz egyel rovidebb. Igy a legutolso helyen
    //mindig marad egy 0x00
    cmd->lineBufferSize--;
}
//------------------------------------------------------------------------------
//Prompt kiirasa a konzolra
void MyCmdLine_putPrompt(MyCmdLine_t* cmd)
{
    MyCmdLine_putString(cmd, cmd->configs.promptString);
}
//------------------------------------------------------------------------------
//Parancs vegrehajtasnal hiba string kuldese a konzolra
void MyCmdLine_putError(MyCmdLine_t* cmd, const char* errorStr)
{
    MyCmdLine_putString(cmd, "ERROR:");
    MyCmdLine_putString(cmd, errorStr);
    MyCmdLine_putChar(cmd, (char)'\n');
}
//------------------------------------------------------------------------------
// A FIFO elejetol mert eltolast a korpuffer fizikai indexere kepezi.
static uint32_t MyCmdLine_historyIndex(const MyCmdLine_t* cmd, uint32_t offset)
{
    uint32_t tailSize = cmd->configs.historyBufferSize - cmd->historyStart;
    if (offset >= tailSize)
    {
        return offset - tailSize;
    }
    return cmd->historyStart + offset;
}
//------------------------------------------------------------------------------
// A sorokat lezaro nullaval egyutt menti, igy nincs fix meretu rekordhely.
static void MyCmdLine_saveHistory(MyCmdLine_t* cmd)
{
    uint32_t size = cmd->lineLength + 1U;
    uint32_t capacity = cmd->configs.historyBufferSize;
    char* history = cmd->configs.historyBuffer;

    if ((cmd->lineLength == 0U) || (size > capacity))
    {
        return;
    }

    // Ha nincs eleg hely, egesz rekordokat ejtunk ki a FIFO elejerol.
    while (size > capacity - cmd->historyUsed)
    {
        char c;
        do
        {
            c = history[cmd->historyStart];
            cmd->historyStart = MyCmdLine_historyIndex(cmd, 1U);
            cmd->historyUsed--;
        } while (c != '\0');
    }

    for (uint32_t i = 0U; i < size; i++)
    {
        uint32_t index = MyCmdLine_historyIndex(cmd, cmd->historyUsed);
        history[index] = cmd->lineBuffer[i];
        cmd->historyUsed++;
    }
}
//------------------------------------------------------------------------------
// A kiirt sorszakasz vegetol visszalep a szerkesztesi kurzorig.
static void MyCmdLine_restoreCursor(MyCmdLine_t* cmd, uint32_t viewEnd)
{
    uint32_t tail = viewEnd - cmd->cursor;
    if (tail > 0U)
    {
        char sequence[16];
        snprintf(sequence, sizeof(sequence), "\x1b[%luD", (unsigned long) tail);
        MyCmdLine_putString(cmd, sequence);
    }
}
//------------------------------------------------------------------------------
// Kiszamolja, mennyi hely marad a prompt es a jobb szel kozott.
static uint32_t MyCmdLine_viewWidth(const MyCmdLine_t* cmd)
{
    size_t promptWidth = strlen(cmd->configs.promptString);
    if (promptWidth >= MY_CMDLINE_TERMINAL_COLUMNS - 1U)
    {
        return 1U;
    }
    return MY_CMDLINE_TERMINAL_COLUMNS - 1U - (uint32_t) promptWidth;
}
//------------------------------------------------------------------------------
// Hosszu sornal vizszintesen gorget, hogy a kurzor egy sorban maradjon.
static void MyCmdLine_redraw(MyCmdLine_t* cmd, uint32_t width)
{
    if (cmd->lineLength <= width)
    {
        cmd->viewStart = 0U;
    }
    else if (cmd->cursor < cmd->viewStart)
    {
        cmd->viewStart = cmd->cursor;
    }
    else if (cmd->cursor - cmd->viewStart > width)
    {
        cmd->viewStart = cmd->cursor - width;
    }

    uint32_t visible = cmd->lineLength - cmd->viewStart;
    if (visible > width)
    {
        visible = width;
    }
    uint32_t end = cmd->viewStart + visible;

    // Csak a lathato reszt adjuk at a szinkron szovegkiiro callbacknek.
    char saved = cmd->lineBuffer[end];
    cmd->lineBuffer[end] = '\0';
    MyCmdLine_putChar(cmd, '\r');
    MyCmdLine_putPrompt(cmd);
    MyCmdLine_putString(cmd, &cmd->lineBuffer[cmd->viewStart]);
    cmd->lineBuffer[end] = saved;
    MyCmdLine_putString(cmd, "\x1b[K");
    MyCmdLine_restoreCursor(cmd, end);
}
//------------------------------------------------------------------------------
// Betolti a szomszedos parancsot, es ujrarajzolja a szerkesztheto sort.
static void MyCmdLine_recallHistory(MyCmdLine_t* cmd, bool older)
{
    uint32_t offset = cmd->historyOffset;
    char* history = cmd->configs.historyBuffer;

    if (older)
    {
        if (offset == 0U)
        {
            return;
        }

        // Atlepjuk az elozo sor nullajat, majd visszakeressuk az elejet.
        offset--;
        while (offset > 0U)
        {
            if (history[MyCmdLine_historyIndex(cmd, offset - 1U)] == '\0')
            {
                break;
            }
            offset--;
        }
    }
    else
    {
        if (offset == cmd->historyUsed)
        {
            return;
        }

        // Az aktualis sor nullaja utani pozicio a kovetkezo sor eleje.
        while (history[MyCmdLine_historyIndex(cmd, offset)] != '\0')
        {
            offset++;
        }
        offset++;
    }

    // A legujabb parancs utan egy ures szerkesztosor kovetkezik.
    cmd->historyOffset = offset;
    cmd->lineLength = 0U;
    while (offset < cmd->historyUsed)
    {
        char c = history[MyCmdLine_historyIndex(cmd, offset)];
        if (c == '\0')
        {
            break;
        }
        cmd->lineBuffer[cmd->lineLength] = c;
        cmd->lineLength++;
        offset++;
    }
    cmd->lineBuffer[cmd->lineLength] = '\0';
    cmd->cursor = cmd->lineLength;
    cmd->viewStart = 0U;

    if (!cmd->flags.echoOff)
    {
        MyCmdLine_redraw(cmd, MyCmdLine_viewWidth(cmd));
    }
}
//------------------------------------------------------------------------------
// Beszur egy karaktert a kurzornal, es kiirja a jobbra eltolt sorveget.
static void MyCmdLine_insert(MyCmdLine_t* cmd, char c)
{
    if (cmd->lineLength == cmd->lineBufferSize)
    {
        return;
    }

    char* position = &cmd->lineBuffer[cmd->cursor];
    memmove(position + 1, position, cmd->lineLength - cmd->cursor + 1U);
    *position = c;
    cmd->lineLength++;
    cmd->cursor++;

    if (!cmd->flags.echoOff)
    {
        uint32_t width = MyCmdLine_viewWidth(cmd);
        if (cmd->lineLength > width)
        {
            MyCmdLine_redraw(cmd, width);
        }
        else
        {
            MyCmdLine_putString(cmd, position);
            MyCmdLine_restoreCursor(cmd, cmd->lineLength);
        }
    }
}
//------------------------------------------------------------------------------
// Torli a kurzor alatti karaktert, es ujrarajzolja a megmaradt sorveget.
static void MyCmdLine_delete(MyCmdLine_t* cmd)
{
    if (cmd->cursor == cmd->lineLength)
    {
        return;
    }

    char* position = &cmd->lineBuffer[cmd->cursor];
    memmove(position, position + 1, cmd->lineLength - cmd->cursor);
    cmd->lineLength--;

    if (!cmd->flags.echoOff)
    {
        uint32_t width = MyCmdLine_viewWidth(cmd);
        if ((cmd->viewStart != 0U) || (cmd->lineLength > width))
        {
            MyCmdLine_redraw(cmd, width);
        }
        else
        {
            MyCmdLine_putString(cmd, position);
            MyCmdLine_putString(cmd, "\x1b[K");
            MyCmdLine_restoreCursor(cmd, cmd->lineLength);
        }
    }
}
//------------------------------------------------------------------------------
// A kurzort egy karakterrel mozgatja a szerkesztett sor hatarain belul.
static void MyCmdLine_moveCursor(MyCmdLine_t* cmd, bool left)
{
    if (left)
    {
        if (cmd->cursor == 0U)
        {
            return;
        }
        cmd->cursor--;
    }
    else
    {
        if (cmd->cursor == cmd->lineLength)
        {
            return;
        }
        cmd->cursor++;
    }

    if (!cmd->flags.echoOff)
    {
        uint32_t width = MyCmdLine_viewWidth(cmd);
        if ((cmd->cursor < cmd->viewStart) ||
            (cmd->cursor - cmd->viewStart > width))
        {
            MyCmdLine_redraw(cmd, width);
        }
        else
        {
            MyCmdLine_putString(cmd, left ? "\x1b[D" : "\x1b[C");
        }
    }
}
//------------------------------------------------------------------------------
// Beolvassa az ANSI CSI es SS3 nyilakat, valamint a CSI 3~ Delete kodot.
static bool MyCmdLine_processEscape(MyCmdLine_t* cmd, uint8_t c)
{
    if (c == 0x1bU)
    {
        cmd->escapeState = kMyCmdLine_escapeStart;
        cmd->escapeParameter = 0U;
        cmd->escapeUnsupported = false;
        return true;
    }

    if (cmd->escapeState == kMyCmdLine_escapeNone)
    {
        return false;
    }

    if (cmd->escapeState == kMyCmdLine_escapeStart)
    {
        cmd->escapeState = kMyCmdLine_escapeNone;
        if (c == '[')
        {
            cmd->escapeState = kMyCmdLine_escapeCsi;
        }
        else if (c == 'O')
        {
            cmd->escapeState = kMyCmdLine_escapeSs3;
        }
        return true;
    }

    // A parameteres kodot a lezaro bajtig olvassuk. A Delete kodja 3~.
    if ((c >= 0x20U) && (c <= 0x3fU))
    {
        if (cmd->escapeParameter == 0U)
        {
            cmd->escapeParameter = c;
        }
        else
        {
            cmd->escapeUnsupported = true;
        }
        return true;
    }

    MyCmdLine_EscapeState_t state = cmd->escapeState;
    cmd->escapeState = kMyCmdLine_escapeNone;
    if (cmd->escapeUnsupported)
    {
        return true;
    }
    if (cmd->escapeParameter != 0U)
    {
        if ((state == kMyCmdLine_escapeCsi) &&
            (cmd->escapeParameter == '3') && (c == '~'))
        {
            MyCmdLine_delete(cmd);
        }
        return true;
    }

    switch (c)
    {
        case 'A': MyCmdLine_recallHistory(cmd, true); break;
        case 'B': MyCmdLine_recallHistory(cmd, false); break;
        case 'C': MyCmdLine_moveCursor(cmd, false); break;
        case 'D': MyCmdLine_moveCursor(cmd, true); break;
        default: break;
    }
    return true;
}
//------------------------------------------------------------------------------
// Menti az eredeti sort, mielott a tokenizalo helyben feldarabolja.
static void MyCmdLine_submit(MyCmdLine_t* cmd)
{
    if (!cmd->flags.echoOff)
    {
        MyCmdLine_putChar(cmd, '\n');
    }

    MyCmdLine_saveHistory(cmd);
    MyCmdLine_tokenise(cmd);
    MyCmdLine_execute(cmd);
    cmd->lineLength = 0U;
    cmd->cursor = 0U;
    cmd->viewStart = 0U;
    cmd->lineBuffer[0] = '\0';
    cmd->historyOffset = cmd->historyUsed;

    if (!cmd->skipPrompt)
    {
        MyCmdLine_putPrompt(cmd);
    }
    cmd->skipPrompt = false;
}
//------------------------------------------------------------------------------
// Feldolgoz egy bemeneti bajtot. A CR, LF es CRLF egyarant sorvege.
// ANSI/VT100 billentyuszekvenciakkal szerkesztheto es felidezheto a sor.
void MyCmdLine_feeding(MyCmdLine_t* cmd, char newChar)
{
    // A CR azonnal inditja a parancsot. A hozza tartozo LF-et elnyeljuk.
    bool swallowLf = cmd->swallowLf;
    cmd->swallowLf = newChar == CHAR_CR;
    if ((newChar == CHAR_LF) && (swallowLf))
    {
        return;
    }
    if ((newChar == CHAR_CR) || (newChar == CHAR_LF))
    {
        cmd->escapeState = kMyCmdLine_escapeNone;
        MyCmdLine_submit(cmd);
        return;
    }
    if (MyCmdLine_processEscape(cmd, (uint8_t) newChar))
    {
        return;
    }

    // A 0x7f is gyakori Backspace kod. Az elore torles CSI 3~.
    if ((newChar == CHAR_BACKSPACE) || (newChar == 0x7f))
    {
        if (cmd->cursor > 0U)
        {
            MyCmdLine_moveCursor(cmd, true);
            MyCmdLine_delete(cmd);
        }
        return;
    }

    // A tab egy szokoz, igy a terminal kurzora es a buffer indexe egyutt mozog.
    if (newChar == CHAR_TAB)
    {
        newChar = CHAR_SPACE;
    }
    if ((newChar >= CHAR_SPACE) && ((uint8_t) newChar < 0x7fU))
    {
        MyCmdLine_insert(cmd, newChar);
    }
}
//------------------------------------------------------------------------------
//Parancssor szetbontasa szavakra. A felesleges szokozek kihagyasa
static void MyCmdLine_tokenise(MyCmdLine_t* cmd)
{
    //argumentum leirok nullazasa
    memset(cmd->args, 0, sizeof(cmd->args));

    //Talalt argumentumok szamanak nullazasa
    cmd->argsCount=0;

    //Src a forrast cimzi. (parancssor line buffert)
    char* src=cmd->lineBuffer;

    //1, ha szokoz vagy tab atugralas van
    //(indulaskor 1, hogy atugralhassa a kezdeti spaceket)
    uint32_t  skip=1;

    MyCmdLine_Argument_t* argument=&cmd->args[0];
    //A soron levo szo/argumentum hosszanak szamlaloja
    uint32_t lengthCnt=0;

    //Egy lezaro space elhelyezese az utolso begepelt karakter utan.
    //Ez azert kell, mert majd a tokenizalo rutin a legutolso szo vege utan is
    //talalhasson egy spacet, amire a tokent lezarhatja.
    cmd->lineBuffer[cmd->lineLength]=' ';

    //Vegig a sor karakterein...
    //(A beszurt space miatt 1-el hoszabb a ciklus)
    for(int i=(int)cmd->lineLength+1; i>0; i--, src++)
    {
        //Vesszuk a soron kovetkezo karaktert
        char C=*src;

        //felesleges szokozek, es tabok atugralasa
        if ((C==CHAR_SPACE) || (C==CHAR_TAB))
        {	//szokoz vagy tab
            if (skip)
            {   //ha atugralas van, akkor ugrik
                continue;
            }
            else
            {	//Nincs atugralas. Ez egy argumentum/szo vege.

                //Erre a poziciora egy szavat lezaro 0x00 lesz elhelyezve, hogy
                //stringkent tudjuk majd kezelni
                *src=0x00;
                //hossz beallitasa
                argument->length=(uint16_t)lengthCnt;
                //uj argumentum bejegyzesre allas
                argument++;
                //argumentumok szamlalojanak novelese
                cmd->argsCount++;
                //tovabbi szokozek/tabok atugralasa
                skip=1;
                if (cmd->argsCount>=MY_CMDLINE_MAX_ARGUMENTS_COUNT)
                {   //Nem kezel tobb argumentumot.
                    //A tokenizalasnak vege. A tobbit eldobja.
                    //TODO: esetleg lehetne jelezni valahol
                    break;
                }
                continue;
            }
        } else
        {	//normal karakter, amelyik a szohoz tartozik
            if (skip)
            {	//atugralas volt
                //(tehat keressuk a szo elejet, ami most lett meg)

                //szo kezdete raalitva erre a poziciora
                argument->str=src;
                //hossz szamlalo nullazasa (az if utan 1-lesz, tehat ezt a
                //karaktert is beleszamolja)
                lengthCnt=0;
                //nem ugral tovabb at karaktereket. Keresi helyett a szohoz
                //tartozo tovabbi betuket...
                skip=0;
            }
        }

        //szo/argumentum hossz novelese
        lengthCnt++;
    } //for i

}
//------------------------------------------------------------------------------
//Parancs/argumentum hasonlito fuggveny
//visszateresi ertek 0, ha nem egyezik. 1, ha egyezik
int MyCmdLine_compare(const char* str1, const char* str2)
{
    while(1)
    {
        if (*str1 != *str2)
        {	//ket karakter nem egyezik
            break;
        }

        //A ket karakter egyezik
        if (*str1==0x00)
        {   //A ket karakter egyezik, es ez a veguk, mert 0x00 a lezaras.
            return 1;
        }

        str1++;
        str2++;
    }
    //A ciklus kilepett, es nem volt egyezes, vagy string vege
    //nem egyeznek

    return 0;
}
//------------------------------------------------------------------------------
//Parancs keresese es ha van olyan, akkor annak vegrahajtasa...
static void MyCmdLine_execute(MyCmdLine_t* cmd)
{
    //Ha ures a parancssor, akkor nincs mit tenni
    if (cmd->argsCount==0) return;

    //Ez cimzi vegig a parancs tablazatot
    const MyCmdLine_CmdTable_t* item=
                            (const MyCmdLine_CmdTable_t*)cmd->configs.cmdTable;
    int found=0;

    while(1)
    {
        //Ellenorzes, hogy a tablazaton vegig ertunk-e
        if (item->cmdStr==0x00) break;

        //Prancs hasonlitasa...
        //A legelso szo a hasonlitott parancs
        if (MyCmdLine_compare(cmd->args[0].str, (const char*) item->cmdStr))
        {   //parancs egyezes!
            //Ellenorzes, hogy a parancshoz eloirt argumentum szam megvan-e...
            uint32_t Temp=cmd->argsCount-1;
            if ((Temp<item->minArgumentsCount) ||
                (Temp>item->maxArgumentsCount))
            {   //Kevesebb vagy tobb az argumentum, mint amennyi elo van irva
                MyCmdLine_putError(cmd, MyCmdLine_str_argumentsCount);
            } else
            {   //argumentumok szama rendben
                //Callback fuggveny meghivasa.
                MyCmdLine_Func_t* func=item->cmdFunc;
                ASSERT(func);
                func(cmd);
            }

            found=1;

            //Kilepes a ciklusbol. Nem kell tovabbiakban parancsot hasonlitgatni
            break;
        }

        //Uj tablazati sor kijelolese
        item++;
    }

    if (found==0)
    {   //nem talalta meg a parancsot
        MyCmdLine_putError(cmd, MyCmdLine_str_unknownCommand);
    }
}
//------------------------------------------------------------------------------
//egyetlen karakter kiirasa a konzolra
void MyCmdLine_putChar(MyCmdLine_t* cmd, char c)
{
    cmd->configs.putCharFunc(c, cmd->configs.userData);
}
//------------------------------------------------------------------------------
//Sring kiirasa a konzolra
void MyCmdLine_putString(MyCmdLine_t* cmd, const char* str)
{
    cmd->configs.putStringFunc(str, cmd->configs.userData);
}
//------------------------------------------------------------------------------
//Beallithato vele, hogy a parancs lefutasa utan ne tegyen promptot.
void MyCmdLine_skipPrompt(MyCmdLine_t* cmd)
{
    cmd->skipPrompt=true;
}
//------------------------------------------------------------------------------
