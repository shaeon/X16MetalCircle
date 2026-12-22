/* lang.h - the menu in Spanish or English: L("texto", "text"). Sources are UTF-8. */
#ifndef X16METAL_LANG_H
#define X16METAL_LANG_H
#ifdef __cplusplus
extern "C" {
#endif
extern int g_lang;                        /* 0 = Spanish, 1 = English */
#ifdef __cplusplus
}
#endif
#define L(es, en) (g_lang ? (en) : (es))
#endif
