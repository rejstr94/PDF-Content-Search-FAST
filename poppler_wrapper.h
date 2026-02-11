#ifndef POPPLER_WRAPPER_H
#define POPPLER_WRAPPER_H

#ifdef __cplusplus
extern "C" {
#endif

int poppler_pdf_contains_word(const char *path, const char *word_lower);

#ifdef __cplusplus
}
#endif

#endif
