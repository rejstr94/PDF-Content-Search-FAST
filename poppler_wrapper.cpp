#include <poppler-document.h>
#include <poppler-page.h>
#include <poppler-global.h>
#include <string>

extern "C" {
#include "poppler_wrapper.h"
}

extern "C" int poppler_pdf_contains_word(const char *path, const char *word_lower)
{
    poppler::document *doc = poppler::document::load_from_file(std::string(path));
    if (!doc) return 0;

    poppler::ustring term = poppler::ustring::from_utf8(word_lower, -1);
    int npages = doc->pages();

    for (int i = 0; i < npages; i++) {
        poppler::page *pg = doc->create_page(i);
        if (!pg) continue;

        poppler::rectf r;
        bool found = pg->search(term, r,
                                poppler::page::search_from_top,
                                poppler::case_insensitive);
        delete pg;
        if (found) {
            delete doc;
            return 1;
        }
    }

    delete doc;
    return 0;
}
