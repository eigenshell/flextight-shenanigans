/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_catalogue.h"
#include "ft_emulsion.h"
#include "test/ftest.h"

/* an id is lowercase letters, digits and single hyphens */
static int is_good_id(const char* id) {
  size_t length = strlen(id);
  if(length == 0 || id[0] == '-' || id[length - 1] == '-') return 0;
  for(size_t i = 0; i < length; i++) {
    char c = id[i];
    int ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    if(!ok) return 0;
    if(c == '-' && id[i + 1] == '-') return 0;
  }
  return 1;
}

static ft_render_mode mode_for(ft_film_process process) {
  switch(process) {
    case FT_PROCESS_COLOUR_NEGATIVE:
      return FT_RENDER_NEGATIVE;
    case FT_PROCESS_SLIDE:
      return FT_RENDER_SLIDE;
    case FT_PROCESS_BW:
      return FT_RENDER_BW;
  }
  return FT_RENDER_NEGATIVE;
}

int main(void) {
  uint32_t films = 0;
  for(const ft_film_stock* film; (film = ft_get_film_stock_at(films)) != NULL;
      films++) {
    CHECK(is_good_id(film->id));
    CHECK(film->name[0] != '\0' && film->brand[0] != '\0');
    /* ids are unique: the first film with this id is this one */
    CHECK(ft_find_film_stock(film->id) == film);
    /* the emulsion exists and prints this kind of film */
    const ft_emulsion* emulsion = ft_find_emulsion(film->emulsion);
    CHECK(emulsion != NULL);
    CHECK(emulsion->mode == mode_for(film->process));
  }
  CHECK(films > 90);
  CHECK(ft_find_film_stock("kodak-gold-200") != NULL);
  CHECK(strcmp(ft_find_film_stock("kodak-gold-200")->name, "Kodak Gold 200") ==
        0);
  CHECK(ft_find_film_stock("fujicolor-c200") != NULL);
  CHECK(ft_find_film_stock("no-such-film") == NULL);
  CHECK(ft_find_film_stock(NULL) == NULL);

  uint32_t finishes = 0;
  uint32_t per_process[3] = {0, 0, 0};
  for(const ft_finish_name* finish;
      (finish = ft_get_finish_name_at(finishes)) != NULL; finishes++) {
    CHECK(is_good_id(finish->id));
    CHECK(ft_find_finish_name(finish->id) == finish);
    CHECK(finish->processes != 0);
    for(uint32_t p = 0; p < 3; p++) {
      if(ft_does_finish_suit(finish, (ft_film_process)p)) per_process[p]++;
    }
  }
  /* every kind of film has the standard print and more to pick from */
  const ft_finish_name* standard = ft_find_finish_name(FT_FINISH_STANDARD);
  CHECK(standard != NULL);
  for(uint32_t p = 0; p < 3; p++) {
    CHECK(ft_does_finish_suit(standard, (ft_film_process)p));
    CHECK(per_process[p] >= 4);
  }
  CHECK(ft_does_finish_suit(ft_find_finish_name("ilfochrome"),
                            FT_PROCESS_COLOUR_NEGATIVE) == false);
  CHECK(ft_find_finish_name("no-such-look") == NULL);
  return TEST_DONE();
}
