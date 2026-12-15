#ifndef FILM_PICA_SUITE_H
#define FILM_PICA_SUITE_H
#include "film.h"
#include "raw_darkroom.h"
enum { PW=160,PH=120, PN=PW*PH };
typedef enum {COPY, EV_UP, EV_DOWN, WB_GAIN, CCM, FUSED, RESIDENT, ROUNDTRIP,
    BATCH, DIRTY, GRAIN3, GRAIN_SPLIT, RAW_GAIN, POST_GAIN, CUBE17,CUBE33,CUBE_HDR, STACK17,STACK33,STACK_SQRT, PCOUNT} PMode;
typedef enum {REP,MUL,MAD,SUB,LERP} POp;
typedef enum {T0,T1,T2,PREV,CONST_RGB,VERT} PSrc;
typedef struct {POp op; PSrc a,b,c; unsigned channel,scale; uint8_t k[3];} PStage;
typedef struct {PStage ops[6]; unsigned count,units;} PPass;
typedef struct {PPass pass[2]; unsigned passes; PMode mode;} PPlan;
typedef struct {
    uint64_t pack,flush,submit,transfer,wait,layout,wall;
    unsigned draws,updates,reads,low_linear,low_vram;
} PTime;
typedef struct {
    FilmRgb *cube;
    unsigned side;
    float limit;
    bool stack,shaped;
    FilmRecipe recipe;
    FilmDevelopGrade grade;
    float gains[1024];
} PTable;
extern const char *const p_names[PCOUNT];
FilmStatus p_compile(const char *,PMode,PPlan *);
FilmStatus p_table(const char *,PMode,const FilmLut *,PTable *);
void p_reference(PMode,const PTable *,const FilmRgb *,uint8_t *,bool);
void p_input(const FilmRawScene *,unsigned,unsigned,FilmRgb *);
float p_luma(FilmRgb);
unsigned p_noise(unsigned,unsigned);
uint8_t p_byte(float);
FilmStatus p_device(const char *,const char *,const FilmRawScene *,const FilmLut *,
                    void (*restore_units)(void),bool (*progress)(const char *,unsigned,unsigned));
#endif
