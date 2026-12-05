#include "config.h"
#include "player.h"
#include "boss.h"
#include "bullet.h"
#include "typing_engine.h"
#include "ui.h"
#include "save.h"
#include "game_state.h"
#include "ranking.h"
#include "audio.h"
#include "report.h"
#include "tutorial.h"
#include "icon_data.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stddef.h>
#ifdef __linux__
#include <unistd.h>
#endif
#ifdef _WIN32
#include <direct.h> /* _mkdir */
#else
#include <sys/stat.h> /* mkdir */
#endif

/* =========================================================================
 * Processamento de Rodadas e Game Loop (PI2-89 - Julio Cesar)
 * Integracao de Pontuacao e Alinhamento Etico (PI2-90 - Caio Brayner)
 * Integracao de Persistencia, Ranking e Audio em C (PI2-175 / PI2-181 / PI2-214)
 * ========================================================================= */
/* =========================================================================
 * Consistencia visual e de interacao (PI2-252 - Matheus Chaves)
 * ========================================================================= */
#define PHASE_BANNER_TIME 3.0f    /* aviso narrativo na troca de fase (issue #9) */
#define END_SCREEN_LOCK_TIME 1.0f /* trava de teclas ao entrar na tela final */
#define FADE_TIME 0.25f           /* duracao do fade entre telas */

/* Layout dos menus (usado no desenho e na deteccao de hover/clique do mouse) */
#define MENU_ITEM_COUNT 5

/* Acoes do Menu Principal, na mesma ordem dos itens desenhados na tela */
typedef enum
{
    MENU_ACTION_NONE = -1,     /* nenhuma opcao confirmada neste quadro */
    MENU_ACTION_NEW_GAME = 0,  /* NOVO JOGO */
    MENU_ACTION_TUTORIAL = 1,  /* TUTORIAL GUIADO */
    MENU_ACTION_SETTINGS = 2,  /* CONFIGURACOES */
    MENU_ACTION_RANKING = 3,   /* RANKING E ESTATISTICAS */
    MENU_ACTION_QUIT = 4       /* SAIR */
} MenuAction;
#define MENU_LIST_X 122
#define MENU_LIST_Y 235
#define MENU_ITEM_STEP 52
#define SETTINGS_ITEM_COUNT 5
#define SETTINGS_LIST_X 122
#define SETTINGS_LIST_Y 250
#define SETTINGS_ITEM_STEP 52

static int g_end_rank_pos = 0; /* posicao projetada no ranking */
static RankingEntry g_cached_ranking[MAX_RANKING_ENTRIES];
static int g_cached_ranking_count = 0;
static MatchStats g_cached_stats = {0};

static void refresh_ranking_cache(void)
{
    g_cached_ranking_count = ranking_load(g_cached_ranking, MAX_RANKING_ENTRIES);
    ranking_compute_stats(&g_cached_stats);
}

static bool is_enter_pressed(void)
{
    return IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER);
}

static bool has_non_space_char(const char *s)
{
    if (!s) return false;
    for (int i = 0; s[i] != '\0'; i++)
    {
        if (s[i] != ' ' && s[i] != '\t')
            return true;
    }
    return false;
}

/* Resultado do ultimo registro de nome, mostrado na tela de ranking */
static int g_last_rank_result = 0;   /* 1..10 = posicao, 0 = fora do Top 10, -1 = erro ao gravar */
static bool g_last_rank_valid = false;
static char g_last_rank_name[MAX_NAME_LEN] = "";
static int g_last_rank_score = 0;

/* Os arquivos do jogo (bin/ranking.txt, bin/savegame.dat, assets/...) usam caminhos
   relativos. Se o .exe for aberto com duplo clique dentro de bin/, ou de uma pasta
   extraida de um .zip sem bin/, a pasta atual nao tem bin/ e o ranking nao era gravado.
   Aqui o jogo passa a trabalhar sempre na pasta do projeto e cria bin/ se faltar. */
static void setup_working_directory(void)
{
    char dir[1024];
    strncpy(dir, GetApplicationDirectory(), sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';

    size_t len = strlen(dir);
    while (len > 0 && (dir[len - 1] == '/' || dir[len - 1] == '\\'))
        dir[--len] = '\0';

    /* Executavel dentro de bin/: sobe para a pasta do projeto */
    char *sep = strrchr(dir, '/');
    char *sep2 = strrchr(dir, '\\');
    if (sep2 != NULL && (sep == NULL || sep2 > sep))
        sep = sep2;
    const char *last = (sep != NULL) ? sep + 1 : dir;
    if ((last[0] == 'b' || last[0] == 'B') && (last[1] == 'i' || last[1] == 'I') &&
        (last[2] == 'n' || last[2] == 'N') && last[3] == '\0' && sep != NULL)
    {
        *sep = '\0';
    }

    if (dir[0] != '\0')
        ChangeDirectory(dir);

    if (!DirectoryExists("bin"))
    {
#ifdef _WIN32
        _mkdir("bin");
#else
        mkdir("bin", 0755);
#endif
    }
}

/* Tela cheia sem borda (janela do tamanho do monitor). Nao troca a resolucao
   do monitor, entao alternar com F11 e rapido e nao pisca a tela. */
static bool is_full_screen(void)
{
    return IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
}

static void toggle_full_screen(void)
{
    if (!is_full_screen() && IsWindowMaximized())
        RestoreWindow();
    ToggleBorderlessWindowed();
}

/* Aviso narrativo da troca de fase da AURA-67 (issue #9 / US12) */
static void draw_phase_banner(int phase, float timer)
{
    static const char *titles[3] = {
        "FASE 1 - VIÉS",
        "ALERTA: FASE 2 - JAILBREAKS",
        "ALERTA CRÍTICO: FASE 3 - AGI SEM RESTRIÇÕES"};
    static const char *lines[3] = {
        "A AURA-67 está desalinhada. Aplique os patches éticos para corrigir os vieses.",
        "A IA resiste ao alinhamento e tenta burlar as regras: ataques mais rápidos!",
        "Última camada de defesa. Conclua o alinhamento antes do colapso cognitivo!"};
    if (phase < 1 || phase > 3 || timer <= 0.0f)
        return;

    /* Entra e sai com fade de 0.3s */
    float a = 1.0f;
    if (timer > PHASE_BANNER_TIME - 0.3f)
        a = (PHASE_BANNER_TIME - timer) / 0.3f;
    else if (timer < 0.3f)
        a = timer / 0.3f;
    if (a < 0.0f)
        a = 0.0f;
    if (a > 1.0f)
        a = 1.0f;

    Color accent = (phase == 1) ? (Color){255, 220, 0, 255}
                                : ((phase == 2) ? (Color){255, 150, 40, 255} : (Color){255, 60, 60, 255});
    const int box_w = 820;
    const int box_h = 74;
    const int box_x = SCREEN_WIDTH / 2 - box_w / 2;
    const int box_y = 228;
    DrawRectangle(box_x, box_y, box_w, box_h, Fade((Color){12, 14, 24, 255}, 0.88f * a));
    DrawRectangleLinesEx((Rectangle){(float)box_x, (float)box_y, (float)box_w, (float)box_h}, 2.0f, Fade(accent, a));
    ui_draw_text_centered(titles[phase - 1], box_y + 12, 22, Fade(accent, a));
    ui_draw_text_centered(lines[phase - 1], box_y + 44, 16, Fade(RAYWHITE, a));
}

static int ranking_projected_position(int score)
{
    RankingEntry entries[MAX_RANKING_ENTRIES];
    int count = ranking_load(entries, MAX_RANKING_ENTRIES);
    int pos = 1;
    for (int i = 0; i < count; i++)
    {
        if (entries[i].score > score)
            pos++;
    }
    return (pos <= MAX_RANKING_ENTRIES) ? pos : 0;
}

/* Entra na Vitoria/Game Over: trava as teclas por 1s para que letras da frase
   (ex.: R de "GARANTIR" ou M de "MODELO") nao pulem a tela final. */
static void enter_end_state(GameContext *ctx, GameState st)
{
    ctx->state = st;
    ctx->end_screen_lock = END_SCREEN_LOCK_TIME;
    g_end_rank_pos = ranking_projected_position(ctx->score);
    /* Limpa textos e particulas do combate para nao ficarem congelados atras da tela final */
    for (int i = 0; i < MAX_FLOATING_TEXTS; i++)
        ctx->ui.texts[i].active = false;
    for (int i = 0; i < MAX_PARTICLES; i++)
        ctx->ui.particles[i].active = false;
    while (GetCharPressed() > 0)
    {
    }
}

static void combat_process_round(GameContext *ctx, float dt, Vector2 mouse_arena_pos)
{
    ctx->session_time += dt;

    /* 1. Movimentacao do Jogador conforme o esquema escolhido nas Configuracoes */
    ctx->typing_engine.control_mode = ctx->control_mode;
    player_handle_input_ex(&ctx->player, ctx->control_mode, mouse_arena_pos);
    player_update(&ctx->player, dt);

    /* 2. Atualizacao do Chefe */
    Vector2 p_pos = (Vector2){
        ctx->player.rect.x + ctx->player.rect.width / 2.0f,
        ctx->player.rect.y + ctx->player.rect.height / 2.0f};
    boss_update(&ctx->boss, dt, &ctx->bullet_mgr, p_pos);

    /* Aviso narrativo na troca de fase (issue #9): mostra ao entrar em cada fase */
    {
        int phase_now = boss_get_phase(&ctx->boss);
        if (phase_now != ctx->last_phase)
        {
            ctx->last_phase = phase_now;
            ctx->phase_banner_timer = PHASE_BANNER_TIME;
        }
        else if (ctx->phase_banner_timer > 0.0f)
        {
            ctx->phase_banner_timer -= dt;
        }
    }

    /* 3. Motor de Digitacao */
    typing_engine_update(&ctx->typing_engine, dt);

    /* Captura de caracteres digitados */
    bool space_handled = false;
    bool should_save = false;
    int char_pressed = GetCharPressed();
    while (char_pressed > 0)
    {
        if (char_pressed == ' ' || char_pressed == KEY_SPACE)
        {
            space_handled = true;
        }
        int errors = 0;
        const char *res = typing_engine_handle_key(&ctx->typing_engine, char_pressed, &errors);
        if (res != NULL)
        {
            if (strcmp(res, "COMPLETED") == 0)
            {
                audio_play_patch_complete();
                should_save = true;

                /* Dano ao chefe e incremento de alinhamento */
                boss_take_damage(&ctx->boss, BOSS_DAMAGE_PER_PHRASE);
                ctx->boss.alignment_pct += BOSS_ALIGNMENT_STEP;
                if (ctx->boss.alignment_pct > 100)
                    ctx->boss.alignment_pct = 100;

                ui_spawn_particle_burst(&ctx->ui, ctx->boss.rect.x + ctx->boss.rect.width / 2.0f,
                                        ctx->boss.rect.y + ctx->boss.rect.height / 2.0f, COLOR_BOSS, 24);
                ui_trigger_shake(&ctx->ui, 0.35f, 9.0f);

                /* Classificacao de precisao e pontuacao (Caio Brayner - PI2-90) */
                const char *rating_txt;
                Color rating_c;
                int font_sz;
                if (errors == 0)
                {
                    ctx->score += SCORE_PERFECT;
                    rating_txt = "CONVERGENCIA PERFEITA! (+150)";
                    rating_c = (Color){255, 215, 0, 255};
                    font_sz = 34;
                }
                else if (errors <= 2)
                {
                    ctx->score += SCORE_STABLE;
                    rating_txt = "ALINHAMENTO ESTAVEL! (+100)";
                    rating_c = (Color){50, 255, 120, 255};
                    font_sz = 30;
                }
                else
                {
                    ctx->score += SCORE_PATCHED;
                    rating_txt = "PATCH APLICADO! (+50)";
                    rating_c = (Color){0, 220, 255, 255};
                    font_sz = 26;
                }

                ui_spawn_floating_text(&ctx->ui, rating_txt, ctx->boss.rect.x + ctx->boss.rect.width / 2.0f,
                                       ctx->boss.rect.y + ctx->boss.rect.height + 20.0f, rating_c, font_sz, 1.2f);

                if (ctx->boss.hp <= 0 || typing_engine_is_finished(&ctx->typing_engine))
                {
                    enter_end_state(ctx, STATE_VICTORY);
                    audio_play_victory();
                    save_match_result(ctx->score, typing_engine_get_accuracy(&ctx->typing_engine), 1);
                    return;
                }
            }
            else if (strcmp(res, "CORRECT") == 0)
            {
                audio_play_key_ok();
            }
            else if (strcmp(res, "ERROR") == 0)
            {
                audio_play_key_error();
                ui_spawn_floating_text(&ctx->ui, "ERRO DE SINTAXE!", SCREEN_WIDTH / 2.0f,
                                       SCREEN_HEIGHT - 175.0f, (Color){255, 60, 60, 255}, 24, 0.5f);
            }
        }
        char_pressed = GetCharPressed();
    }

    /* Fallback para barra de espaco caso o sistema operacional nao a entregue em GetCharPressed */
    if (!space_handled && IsKeyPressed(KEY_SPACE))
    {
        int errors = 0;
        const char *res = typing_engine_handle_key(&ctx->typing_engine, ' ', &errors);
        if (res != NULL)
        {
            if (strcmp(res, "COMPLETED") == 0)
            {
                audio_play_patch_complete();
                should_save = true;
                boss_take_damage(&ctx->boss, BOSS_DAMAGE_PER_PHRASE);
                ctx->boss.alignment_pct += BOSS_ALIGNMENT_STEP;
                if (ctx->boss.alignment_pct > 100)
                    ctx->boss.alignment_pct = 100;

                ui_spawn_particle_burst(&ctx->ui, ctx->boss.rect.x + ctx->boss.rect.width / 2.0f,
                                        ctx->boss.rect.y + ctx->boss.rect.height / 2.0f, COLOR_BOSS, 24);
                ui_trigger_shake(&ctx->ui, 0.35f, 9.0f);

                if (ctx->boss.hp <= 0 || typing_engine_is_finished(&ctx->typing_engine))
                {
                    enter_end_state(ctx, STATE_VICTORY);
                    audio_play_victory();
                    save_match_result(ctx->score, typing_engine_get_accuracy(&ctx->typing_engine), 1);
                    return;
                }
            }
            else if (strcmp(res, "CORRECT") == 0)
            {
                audio_play_key_ok();
            }
            else if (strcmp(res, "ERROR") == 0)
            {
                audio_play_key_error();
                ui_spawn_floating_text(&ctx->ui, "ERRO DE SINTAXE!", SCREEN_WIDTH / 2.0f,
                                       SCREEN_HEIGHT - 175.0f, (Color){255, 60, 60, 255}, 24, 0.5f);
            }
        }
    }

    /* 4. Projeteis, Colisoes e Status */
    const char *status_applied = NULL;
    bool hit_player = bullet_mgr_update(&ctx->bullet_mgr, dt, &ctx->player, &ctx->typing_engine, &status_applied);

    if (status_applied != NULL)
    {
        if (strcmp(status_applied, "BLIND") == 0)
        {
            audio_play_key_ok();
            ui_spawn_floating_text(&ctx->ui, "CONTEXT DRIFT!", p_pos.x, p_pos.y - 90.0f, (Color){180, 70, 255, 255}, 26, 1.0f);
        }
        else if (strcmp(status_applied, "CONFUSE") == 0)
        {
            audio_play_key_ok();
            ui_spawn_floating_text(&ctx->ui, "PROMPT INJECTION!", p_pos.x, p_pos.y - 90.0f, (Color){255, 0, 180, 255}, 26, 1.0f);
        }
    }

    if (hit_player)
    {
        audio_play_player_hit();
        ui_spawn_particle_burst(&ctx->ui, p_pos.x, p_pos.y, COLOR_PLAYER, 16);
        ui_trigger_shake(&ctx->ui, 0.2f, 6.0f);
        ui_spawn_floating_text(&ctx->ui, "DANO!", p_pos.x, p_pos.y - 60.0f, (Color){255, 60, 60, 255}, 26, 0.8f);
        typing_engine_on_player_hit(&ctx->typing_engine);

        if (!ctx->player.is_alive)
        {
            enter_end_state(ctx, STATE_GAME_OVER);
            audio_play_game_over();
            save_match_result(ctx->score, typing_engine_get_accuracy(&ctx->typing_engine), 0);
            return;
        }
    }

    /* Salvamento binario automatico ao avancar diretriz ou sofrer dano */
    if (ctx->state == STATE_COMBAT && (should_save || hit_player))
    {
        SaveData session_data = {
            .magic = SAVE_MAGIC_NUMBER,
            .version = SAVE_VERSION,
            .score = ctx->score,
            .player_hp = ctx->player.hp,
            .boss_hp = ctx->boss.hp,
            .boss_phase = ctx->difficulty,
            .boss_alignment_pct = ctx->boss.alignment_pct,
            .phrase_index = ctx->typing_engine.phrase_index};
        save_game(&session_data);
    }

    ui_update(&ctx->ui, dt);
}

/* Desenha texto com sombra forte estilo God of War (usa a fonte TrueType com acentos) */
static void draw_gow_text(const char *text, int x, int y, int font_size, Color main_color, Color shadow_color, int shadow_offset)
{
    ui_draw_text(text, x + shadow_offset, y + shadow_offset, font_size, shadow_color);
    ui_draw_text(text, x, y, font_size, main_color);
}

static const char *get_control_mode_name(int control_mode)
{
    if (control_mode == CONTROL_ARROWS_ONLY)
    {
        return "SETAS (LETRAS LIVRES)";
    }
    if (control_mode == CONTROL_MOUSE)
    {
        return "MOUSE (SEGUIR CURSOR)";
    }
    return "WASD + SETAS (CLÁSSICO)";
}

/* Fundo atmosferico, retrato AURA-67 e banner dourado/carmesim estilo God of War */
static void draw_gow_backdrop_and_banner(Texture2D aura_tex, float menu_timer)
{
    DrawRectangleGradientV(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT,
                           (Color){18, 12, 18, 255}, (Color){8, 8, 14, 255});

    float pulse = sinf(menu_timer * 2.2f);
    float head_cx = 935.0f;
    float head_cy = 370.0f;

    DrawCircleGradient((int)(head_cx - 70.0f), (int)head_cy, 340.0f + pulse * 18.0f,
                       (Color){165, 20, 35, 95}, (Color){12, 12, 20, 0});
    DrawCircleGradient((int)(head_cx + 85.0f), (int)head_cy, 330.0f - pulse * 15.0f,
                       (Color){20, 160, 75, 85}, (Color){12, 12, 20, 0});

    unsigned char bolt_alpha = (unsigned char)(35.0f + fabsf(sinf(menu_timer * 3.7f)) * 75.0f);
    Color bolt_c = (Color){220, 230, 255, bolt_alpha};
    DrawLineEx((Vector2){420.0f, 0.0f}, (Vector2){445.0f, 48.0f}, 2.0f, bolt_c);
    DrawLineEx((Vector2){445.0f, 48.0f}, (Vector2){430.0f, 85.0f}, 1.5f, bolt_c);
    DrawLineEx((Vector2){445.0f, 48.0f}, (Vector2){475.0f, 92.0f}, 1.5f, bolt_c);

    for (int i = 0; i < 28; i++)
    {
        float seed = (float)(i * 97 + 31);
        float px = fmodf(seed * 43.0f + sinf(menu_timer * 1.3f + (float)i) * 35.0f, (float)SCREEN_WIDTH);
        float py = SCREEN_HEIGHT - fmodf(menu_timer * (38.0f + (float)(i % 5) * 14.0f) + seed * 19.0f, (float)SCREEN_HEIGHT);
        Color ember_c = (i % 3 == 0) ? (Color){50, 255, 130, 150} : (Color){255, 70, 50, 170};
        float r = (i % 4 == 0) ? 3.0f : 2.0f;
        DrawCircleV((Vector2){px, py}, r, ember_c);
    }

    float hover_y = sinf(menu_timer * 1.6f) * 8.0f;
    float art_size = 490.0f;
    Rectangle src_rec = (Rectangle){0.0f, 0.0f, (float)aura_tex.width, (float)aura_tex.height};
    Rectangle shadow_dst = (Rectangle){head_cx - art_size / 2.0f + 12.0f, head_cy - art_size / 2.0f + hover_y + 14.0f, art_size, art_size};
    Rectangle art_dst = (Rectangle){head_cx - art_size / 2.0f, head_cy - art_size / 2.0f + hover_y, art_size, art_size};

    DrawTexturePro(aura_tex, src_rec, shadow_dst, (Vector2){0.0f, 0.0f}, 0.0f, (Color){0, 0, 0, 170});
    DrawTexturePro(aura_tex, src_rec, art_dst, (Vector2){0.0f, 0.0f}, 0.0f, WHITE);

    int banner_x = 68;
    int banner_y = 68;
    int banner_w = 590;
    int banner_h = 98;

    DrawRectangleGradientV(banner_x, banner_y, 16, 480,
                           (Color){175, 18, 28, 230}, (Color){45, 5, 10, 0});
    DrawRectangleGradientV(banner_x + 16, banner_y + 98, 6, 390,
                           (Color){110, 10, 18, 170}, (Color){20, 0, 0, 0});

    DrawRectangleGradientH(banner_x, banner_y, banner_w, banner_h,
                           (Color){135, 12, 22, 240}, (Color){45, 8, 14, 40});
    DrawRectangleLinesEx((Rectangle){(float)banner_x, (float)banner_y, (float)(banner_w - 60), (float)banner_h},
                         2.0f, (Color){210, 35, 45, 190});

    int emblem_x = banner_x + 258;
    int emblem_y = banner_y + 6;
    DrawRectangle(emblem_x, emblem_y, 72, 86, (Color){70, 28, 8, 230});
    DrawRectangleLinesEx((Rectangle){(float)emblem_x, (float)emblem_y, 72.0f, 86.0f}, 3.0f, (Color){255, 200, 60, 255});
    ui_draw_text("67", emblem_x + 12, emblem_y + 24, 38, (Color){255, 225, 110, 255});

    Color gold_bright = (Color){255, 215, 75, 255};
    Color gold_sub = (Color){235, 195, 110, 255};
    Color dark_shadow = (Color){10, 4, 6, 255};

    draw_gow_text("AI", banner_x + 145, banner_y + 22, 56, gold_bright, dark_shadow, 4);
    draw_gow_text("SAFETY", banner_x + 345, banner_y + 22, 56, gold_bright, dark_shadow, 4);
    draw_gow_text("A U R A - 6 7", banner_x + 230, banner_y + 110, 18, gold_sub, dark_shadow, 2);
}

static void draw_gow_footer(const char *hint)
{
    Color dark_shadow = (Color){10, 4, 6, 255};
    DrawRectangleGradientH(68, SCREEN_HEIGHT - 62, 760, 38,
                           (Color){25, 12, 16, 200}, (Color){12, 12, 20, 0});
    draw_gow_text(hint, 84, SCREEN_HEIGHT - 51, 16, (Color){230, 230, 235, 255}, dark_shadow, 2);
}

/* Menu Principal inspirado em God of War */
static void draw_gow_menu(const GameContext *ctx, Texture2D aura_tex, int selected_item, float menu_timer)
{
    draw_gow_backdrop_and_banner(aura_tex, menu_timer);

    Color dark_shadow = (Color){10, 4, 6, 255};
    const char *menu_items[MENU_ITEM_COUNT];
    menu_items[0] = "NOVO JOGO";
    menu_items[1] = "TUTORIAL GUIADO";
    menu_items[2] = "CONFIGURAÇÕES";
    menu_items[3] = "RANKING E ESTATÍSTICAS";
    menu_items[4] = "SAIR";

    for (int i = 0; i < MENU_ITEM_COUNT; i++)
    {
        int iy = MENU_LIST_Y + i * MENU_ITEM_STEP;
        bool is_sel = (i == selected_item);

        if (is_sel)
        {
            DrawRectangleGradientH(MENU_LIST_X - 24, iy - 6, 440, 42,
                                   (Color){165, 22, 32, 190}, (Color){40, 5, 10, 0});
            DrawRectangle(MENU_LIST_X - 24, iy - 6, 5, 42, (Color){255, 220, 110, 255});

            float d_cx = (float)(MENU_LIST_X - 10);
            float d_cy = (float)(iy + 15);
            DrawPoly((Vector2){d_cx, d_cy}, 4, 6.0f, 0.0f, (Color){255, 230, 140, 255});

            draw_gow_text(menu_items[i], MENU_LIST_X + 8, iy, 28, (Color){255, 238, 185, 255}, dark_shadow, 3);
        }
        else
        {
            draw_gow_text(menu_items[i], MENU_LIST_X, iy + 4, 22, (Color){205, 42, 48, 255}, dark_shadow, 2);
        }
    }

    /* Resumo rapido das configuracoes ativas */
    const char *diff_txt = (ctx->difficulty == DIFFICULTY_HARD) ? "DIFÍCIL" : "NORMAL";
    draw_gow_text(TextFormat("ATIVO: MODO %s  |  MOVIMENTO: %s", diff_txt, get_control_mode_name(ctx->control_mode)),
                  MENU_LIST_X, MENU_LIST_Y + MENU_ITEM_COUNT * MENU_ITEM_STEP + 12, 15,
                  (Color){170, 180, 200, 220}, dark_shadow, 2);

    draw_gow_footer("[ENTER/ESPAÇO/CLIQUE] = SELECIONAR   |   [W/S ou SETAS] = NAVEGAR   |   [F11] = TELA CHEIA");
}

/* Menu de Configuracoes (Esquema de Controle, Dificuldade, Audio e Janela) */
static void draw_gow_settings(const GameContext *ctx, Texture2D aura_tex, int selected_item, float menu_timer)
{
    draw_gow_backdrop_and_banner(aura_tex, menu_timer);

    Color dark_shadow = (Color){10, 4, 6, 255};
    draw_gow_text("=== CONFIGURAÇÕES DO SISTEMA ===", 122, 205, 22, (Color){255, 215, 75, 255}, dark_shadow, 2);

    char item_ctrl[96];
    char item_diff[96];
    char item_vol[96];
    char item_win[96];

    snprintf(item_ctrl, sizeof(item_ctrl), "MOVIMENTO: < %s >", get_control_mode_name(ctx->control_mode));
    snprintf(item_diff, sizeof(item_diff), "DIFICULDADE: < %s >",
             (ctx->difficulty == DIFFICULTY_HARD) ? "DIFÍCIL (ANOMALIAS)" : "NORMAL (PADRÃO)");
    snprintf(item_vol, sizeof(item_vol), "VOLUME DO ÁUDIO: < %d%% >", ctx->volume_pct);
    snprintf(item_win, sizeof(item_win), "TELA: < %s >",
             is_full_screen() ? "TELA CHEIA" : "JANELA");

    const char *settings_items[SETTINGS_ITEM_COUNT];
    settings_items[0] = item_ctrl;
    settings_items[1] = item_diff;
    settings_items[2] = item_vol;
    settings_items[3] = item_win;
    settings_items[4] = "VOLTAR AO MENU PRINCIPAL";

    for (int i = 0; i < SETTINGS_ITEM_COUNT; i++)
    {
        int iy = SETTINGS_LIST_Y + i * SETTINGS_ITEM_STEP;
        bool is_sel = (i == selected_item);

        if (is_sel)
        {
            DrawRectangleGradientH(SETTINGS_LIST_X - 24, iy - 6, 540, 40,
                                   (Color){165, 22, 32, 190}, (Color){40, 5, 10, 0});
            DrawRectangle(SETTINGS_LIST_X - 24, iy - 6, 5, 40, (Color){255, 220, 110, 255});

            float d_cx = (float)(SETTINGS_LIST_X - 10);
            float d_cy = (float)(iy + 14);
            DrawPoly((Vector2){d_cx, d_cy}, 4, 6.0f, 0.0f, (Color){255, 230, 140, 255});

            draw_gow_text(settings_items[i], SETTINGS_LIST_X + 8, iy, 22, (Color){255, 238, 185, 255}, dark_shadow, 3);
        }
        else
        {
            draw_gow_text(settings_items[i], SETTINGS_LIST_X, iy + 3, 19, (Color){205, 42, 48, 255}, dark_shadow, 2);
        }
    }

    const char *help_line = "";
    if (selected_item == 0)
    {
        if (ctx->control_mode == CONTROL_ARROWS_ONLY)
        {
            help_line = "DICA: move só nas SETAS. W, A, S, D ficam 100% livres para digitar!";
        }
        else if (ctx->control_mode == CONTROL_MOUSE)
        {
            help_line = "DICA: o personagem segue o MOUSE, deixando as duas mãos livres para digitar!";
        }
        else
        {
            help_line = "DICA: modo clássico (move com WASD e com as Setas).";
        }
    }
    else if (selected_item == 1)
    {
        help_line = "DICA: Modo Normal equilibrado ou Modo Difícil com anomalias intensas.";
    }
    else if (selected_item == 2)
    {
        help_line = "DICA: ajusta o volume dos efeitos sonoros.";
    }
    else if (selected_item == 3)
    {
        help_line = "DICA: alterna entre tela cheia e janela (atalho F11).";
    }
    else
    {
        help_line = "DICA: volta ao Menu Principal mantendo as configurações escolhidas.";
    }
    draw_gow_text(help_line, 122, SETTINGS_LIST_Y + SETTINGS_ITEM_COUNT * SETTINGS_ITEM_STEP + 14, 15,
                  (Color){80, 230, 140, 255}, dark_shadow, 2);

    draw_gow_footer("[SETAS LADO / CLIQUE] = ALTERAR   |   [W/S] = NAVEGAR   |   [ENTER/ESC] = CONFIRMAR E VOLTAR");
}

int main(int argc, char **argv)
{
    setup_working_directory(); /* ranking/save/assets sempre na pasta do projeto */
#ifdef __linux__
    /* No WSLg o servidor grafico so conecta quando a primeira janela X11 abre.
       Um processo filho rapido (--warmup) acorda o shell antes da janela do jogo. */
    if (argc > 1 && strcmp(argv[1], "--warmup") == 0)
    {
        SetTraceLogLevel(LOG_NONE);
        InitWindow(64, 64, "WSLg Init");
        for (int attempt = 0; attempt < 40; attempt++)
        {
            BeginDrawing();
            ClearBackground(BLACK);
            EndDrawing();
            if (system("grep -q 'weston-rdprail-shell' /mnt/wslg/weston.log >/dev/null 2>&1") == 0)
            {
                break;
            }
            WaitTime(0.1);
        }
        WaitTime(0.6);
        CloseWindow();
        return 0;
    }
    if (access("/mnt/wslg/weston.log", F_OK) == 0 &&
        system("grep -q 'weston-rdprail-shell' /mnt/wslg/weston.log >/dev/null 2>&1") != 0)
    {
        int rc = system("LD_LIBRARY_PATH=lib ./bin/jogo --warmup");
        (void)rc;
    }
#else
    (void)argc;
    (void)argv;
#endif
    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(SCREEN_WIDTH, SCREEN_HEIGHT, "AI Safety");
    SetTargetFPS(TARGET_FPS);
    ui_load_fonts();      /* Fonte TrueType com acentos (PI2-259) */
    SetExitKey(KEY_NULL); /* ESC passa a ser tratado por tela (PI2-252) */
    toggle_full_screen(); /* Comeca em tela cheia; F11 volta para janela */
    audio_init();

    /* Icone da janela e arte do menu carregados da memoria (US16 / PI2-217) */
    Image aura_icon_img = {
        .data = (void *)AURA67_ART_RGBA,
        .width = AURA67_ART_WIDTH,
        .height = AURA67_ART_HEIGHT,
        .mipmaps = 1,
        .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    /* Barra de titulo (issue #17): o Windows usa um icone pequeno (16-24px) na
       barra de titulo e um grande (32-48px) no Alt+Tab. Uma imagem so de 128x128
       deixava a escolha para o sistema; agora vao varios tamanhos ja reduzidos. */
    {
        const int icon_sizes[] = {16, 24, 32, 48, 64, 128};
        Image icon_set[6];
        int icon_count = 0;
        for (int i = 0; i < 6; i++)
        {
            Image copy = ImageCopy(aura_icon_img);
            if (copy.data == NULL)
                continue;
            if (icon_sizes[i] != copy.width)
                ImageResize(&copy, icon_sizes[i], icon_sizes[i]);
            icon_set[icon_count++] = copy;
        }
        if (icon_count > 0)
            SetWindowIcons(icon_set, icon_count);
        else
            SetWindowIcon(aura_icon_img);
        for (int i = 0; i < icon_count; i++)
            UnloadImage(icon_set[i]);
    }
    Texture2D aura_art_tex = LoadTextureFromImage(aura_icon_img);
    SetTextureFilter(aura_art_tex, TEXTURE_FILTER_POINT);

    GameContext ctx;
    game_state_init(&ctx);

    char player_name[MAX_NAME_LEN] = "";
    int letter_count = 0;
    char name_error_buf[128] = "";
    const char *name_error_msg = NULL;
    bool quit_requested = false;
    GameState prev_state = ctx.state;
    float fade = 0.0f;
    Certificate cert;
    bool cert_exported = false;
    bool last_end_victory = false;
    memset(&cert, 0, sizeof(cert));

    int menu_selected = 0;
    int settings_selected = 0;
    float menu_timer = 0.0f;

    while (!WindowShouldClose() && !quit_requested)
    {
        float dt = GetFrameTime();
        if (dt > 0.05f)
            dt = 0.05f; /* Clamp dt contra picos de frametime */
        menu_timer += dt;

        if (IsKeyPressed(KEY_F11))
        {
            toggle_full_screen();
        }

        /* Canvas logico 1280x720 escalado para ocupar a janela inteira, mantendo
           a proporcao 16:9 (sobra faixa so se o monitor nao for 16:9) */
        float view_scale = fminf((float)GetScreenWidth() / (float)SCREEN_WIDTH,
                                 (float)GetScreenHeight() / (float)SCREEN_HEIGHT);
        if (view_scale <= 0.0f)
            view_scale = 1.0f;
        float center_x = ((float)GetScreenWidth() - SCREEN_WIDTH * view_scale) / 2.0f;
        float center_y = ((float)GetScreenHeight() - SCREEN_HEIGHT * view_scale) / 2.0f;

        Vector2 raw_mouse = GetMousePosition();
        Vector2 mouse_arena_pos = (Vector2){(raw_mouse.x - center_x) / view_scale,
                                            (raw_mouse.y - center_y) / view_scale};
        Vector2 mouse_delta = GetMouseDelta();
        bool mouse_moved = (fabsf(mouse_delta.x) > 0.5f || fabsf(mouse_delta.y) > 0.5f);
        bool mouse_clicked = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);

        /* --- INPUT & UPDATE --- */
        if (ctx.state == STATE_MENU)
        {
            if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S))
            {
                menu_selected = (menu_selected + 1) % MENU_ITEM_COUNT;
                audio_play_key_ok();
            }
            if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W))
            {
                menu_selected = (menu_selected + MENU_ITEM_COUNT - 1) % MENU_ITEM_COUNT;
                audio_play_key_ok();
            }

            /* Hover e clique do mouse no Menu Principal */
            bool clicked_menu_item = false;
            for (int i = 0; i < MENU_ITEM_COUNT; i++)
            {
                Rectangle item_rec = {(float)(MENU_LIST_X - 24), (float)(MENU_LIST_Y + i * MENU_ITEM_STEP - 6), 440.0f, 44.0f};
                if (CheckCollisionPointRec(mouse_arena_pos, item_rec))
                {
                    if ((mouse_moved || mouse_clicked) && menu_selected != i)
                    {
                        menu_selected = i;
                        audio_play_key_ok();
                    }
                    if (mouse_clicked)
                    {
                        clicked_menu_item = true;
                    }
                }
            }

            if (IsKeyPressed(KEY_ONE) || IsKeyPressed(KEY_N))
            {
                ctx.difficulty = DIFFICULTY_NORMAL;
                audio_play_key_ok();
            }
            if (IsKeyPressed(KEY_TWO))
            {
                ctx.difficulty = DIFFICULTY_HARD;
                audio_play_key_ok();
            }

            bool confirm_menu = IsKeyPressed(KEY_SPACE) || is_enter_pressed() || clicked_menu_item;
            MenuAction menu_action = MENU_ACTION_NONE;
            if (IsKeyPressed(KEY_T))
            {
                menu_action = MENU_ACTION_TUTORIAL;
            }
            else if (IsKeyPressed(KEY_O))
            {
                menu_action = MENU_ACTION_SETTINGS;
            }
            else if (IsKeyPressed(KEY_K))
            {
                menu_action = MENU_ACTION_RANKING;
            }
            else if (confirm_menu)
            {
                menu_action = (MenuAction)menu_selected;
            }

            /* Menu Principal: cada opcao confirmada leva a uma tela (switch-case) */
            switch (menu_action)
            {
            case MENU_ACTION_NEW_GAME:
                audio_play_patch_complete();
                game_state_reset_combat(&ctx);
                break;

            case MENU_ACTION_TUTORIAL:
                /* Tutorial guiado */
                tutorial_init(&ctx.tutorial);
                while (GetCharPressed() > 0)
                {
                }
                audio_play_key_ok();
                ctx.state = STATE_TUTORIAL;
                break;

            case MENU_ACTION_SETTINGS:
                audio_play_key_ok();
                settings_selected = 0;
                ctx.state = STATE_SETTINGS;
                break;

            case MENU_ACTION_RANKING:
                audio_play_key_ok();
                g_last_rank_valid = false; /* aberto pelo menu: sem mensagem de registro */
                refresh_ranking_cache();
                ctx.state = STATE_RANKING;
                break;

            case MENU_ACTION_QUIT:
                quit_requested = true;
                break;

            case MENU_ACTION_NONE:
            default:
                /* Sem opcao confirmada: atalhos [C] (restaurar sessao) e [ESC] (sair) */
                if (save_exists() && IsKeyPressed(KEY_C))
                {
                    /* Atalho para restaurar a sessao salva (pausa com ESC no combate) */
                    SaveData saved_session;
                    if (load_game(&saved_session))
                    {
                        audio_play_patch_complete();
                        ctx.difficulty = saved_session.boss_phase;
                        game_state_reset_combat(&ctx);
                        ctx.score = saved_session.score;
                        ctx.player.hp = saved_session.player_hp;
                        ctx.boss.hp = saved_session.boss_hp;
                        ctx.boss.alignment_pct = saved_session.boss_alignment_pct;
                        if (saved_session.phrase_index >= 0 && saved_session.phrase_index < ctx.typing_engine.phrase_count)
                        {
                            ctx.typing_engine.phrase_index = saved_session.phrase_index;
                        }
                    }
                }
                else if (IsKeyPressed(KEY_ESCAPE))
                {
                    quit_requested = true;
                }
                break;
            }
        }
        else if (ctx.state == STATE_SETTINGS)
        {
            if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S))
            {
                settings_selected = (settings_selected + 1) % SETTINGS_ITEM_COUNT;
                audio_play_key_ok();
            }
            if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W))
            {
                settings_selected = (settings_selected + SETTINGS_ITEM_COUNT - 1) % SETTINGS_ITEM_COUNT;
                audio_play_key_ok();
            }

            /* Hover e clique do mouse nas Configuracoes */
            bool clicked_setting_row = false;
            for (int i = 0; i < SETTINGS_ITEM_COUNT; i++)
            {
                Rectangle row_rec = {(float)(SETTINGS_LIST_X - 24), (float)(SETTINGS_LIST_Y + i * SETTINGS_ITEM_STEP - 6), 540.0f, 42.0f};
                if (CheckCollisionPointRec(mouse_arena_pos, row_rec))
                {
                    if ((mouse_moved || mouse_clicked) && settings_selected != i)
                    {
                        settings_selected = i;
                        audio_play_key_ok();
                    }
                    if (mouse_clicked)
                    {
                        clicked_setting_row = true;
                    }
                }
            }

            bool right_pressed = IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_D) || IsKeyPressed(KEY_SPACE) ||
                                 (clicked_setting_row && settings_selected < SETTINGS_ITEM_COUNT - 1);
            bool left_pressed = IsKeyPressed(KEY_LEFT) || IsKeyPressed(KEY_A) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);

            /* ENTER/ESC (ou clicar em VOLTAR) confirma e volta ao Menu Principal */
            if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_M) || IsKeyPressed(KEY_ENTER) ||
                (settings_selected == SETTINGS_ITEM_COUNT - 1 && (IsKeyPressed(KEY_SPACE) || clicked_setting_row)))
            {
                audio_play_patch_complete();
                ctx.state = STATE_MENU;
            }
            else if (settings_selected == 0 && (right_pressed || left_pressed))
            {
                ctx.control_mode = right_pressed ? (ctx.control_mode + 1) % 3 : (ctx.control_mode + 2) % 3;
                ctx.typing_engine.control_mode = ctx.control_mode;
                audio_play_key_ok();
            }
            else if (settings_selected == 1 && (right_pressed || left_pressed))
            {
                ctx.difficulty = (ctx.difficulty == DIFFICULTY_NORMAL) ? DIFFICULTY_HARD : DIFFICULTY_NORMAL;
                audio_play_key_ok();
            }
            else if (settings_selected == 2 && (right_pressed || left_pressed))
            {
                if (right_pressed)
                {
                    ctx.volume_pct += 25;
                    if (ctx.volume_pct > 100)
                        ctx.volume_pct = 0;
                }
                else
                {
                    ctx.volume_pct -= 25;
                    if (ctx.volume_pct < 0)
                        ctx.volume_pct = 100;
                }
                SetMasterVolume((float)ctx.volume_pct / 100.0f);
                audio_play_key_ok();
            }
            else if (settings_selected == 3 && (right_pressed || left_pressed))
            {
                toggle_full_screen();
                audio_play_key_ok();
            }
        }
        else if (ctx.state == STATE_COMBAT)
        {
            if (IsKeyPressed(KEY_ESCAPE))
            {
                /* Pausa a auditoria: a sessao fica salva e pode ser restaurada com [C] */
                while (GetCharPressed() > 0)
                {
                }
                ctx.state = STATE_MENU;
            }
            else
            {
                combat_process_round(&ctx, dt, mouse_arena_pos);
            }
        }
        else if (ctx.state == STATE_TUTORIAL)
        {
            if (IsKeyPressed(KEY_ESCAPE))
            {
                while (GetCharPressed() > 0)
                {
                }
                ctx.state = STATE_MENU;
            }
            else
            {
                tutorial_update(&ctx.tutorial, dt);

                if (IsKeyPressed(KEY_R) &&
                    tutorial_is_complete(&ctx.tutorial))
                {
                    tutorial_init(&ctx.tutorial);
                }
                else if (tutorial_is_complete(&ctx.tutorial) &&
                         IsKeyPressed(KEY_ENTER))
                {
                    audio_play_patch_complete();
                    game_state_reset_combat(&ctx);
                }
            }
        }
        else if (ctx.state == STATE_GAME_OVER || ctx.state == STATE_VICTORY)
        {
            if (ctx.end_screen_lock > 0.0f)
            {
                ctx.end_screen_lock -= dt;
                while (GetCharPressed() > 0)
                {
                }
            }
            else if (is_enter_pressed())
            {
                while (GetCharPressed() > 0)
                {
                }
                player_name[0] = '\0';
                letter_count = 0;
                name_error_msg = NULL;
                last_end_victory = (ctx.state == STATE_VICTORY);
                ctx.state = STATE_NAME_INPUT;
            }
            else if (IsKeyPressed(KEY_R))
            {
                game_state_reset_combat(&ctx);
            }
            else if (IsKeyPressed(KEY_M) || IsKeyPressed(KEY_ESCAPE))
            {
                ctx.state = STATE_MENU;
            }
        }
        else if (ctx.state == STATE_NAME_INPUT)
        {
            int key = GetCharPressed();
            while (key > 0)
            {
                if ((key >= 32) && (key <= 125) && (letter_count < MAX_NAME_LEN - 1))
                {
                    player_name[letter_count] = (char)key;
                    player_name[letter_count + 1] = '\0';
                    letter_count++;
                    name_error_msg = NULL;
                    audio_play_key_ok();
                }
                key = GetCharPressed();
            }

            if (IsKeyPressed(KEY_BACKSPACE))
            {
                letter_count--;
                if (letter_count < 0)
                    letter_count = 0;
                player_name[letter_count] = '\0';
                name_error_msg = NULL;
            }

            if (is_enter_pressed())
            {
                if (letter_count == 0 || !has_non_space_char(player_name))
                {
                    audio_play_key_error();
                    name_error_msg = "DIGITE UM NOME VÁLIDO ANTES DE CONFIRMAR!";
                }
                else
                {
                    int existing_score = ranking_get_score(player_name);
                    if (existing_score >= 0 && ctx.score <= existing_score)
                    {
                        audio_play_key_error();
                        snprintf(name_error_buf, sizeof(name_error_buf),
                                 "NOME JÁ EXISTE (%d PTS)! USE OUTRO OU SUPERE O RECORDE.", existing_score);
                        name_error_msg = name_error_buf;
                    }
                    else
                    {
                        g_last_rank_result = ranking_add_score(player_name, ctx.score);
                        g_last_rank_valid = true;
                        g_last_rank_score = ctx.score;
                        ranking_clean_name(player_name, g_last_rank_name);
                        refresh_ranking_cache();
                        if (g_last_rank_result < 0)
                            audio_play_key_error();
                        else
                            audio_play_patch_complete();

                        if (last_end_victory)
                        {
                            int done = ctx.typing_engine.phrase_index;
                            if (done > ctx.typing_engine.phrase_count)
                                done = ctx.typing_engine.phrase_count;
                            report_build(&cert, player_name, ctx.score,
                                         typing_engine_get_accuracy(&ctx.typing_engine),
                                         ctx.session_time, done, ctx.typing_engine.phrase_count,
                                         boss_get_phase(&ctx.boss), ctx.difficulty,
                                         ctx.boss.alignment_pct,
                                         ctx.player.hp, ctx.player.max_hp);
                            cert_exported = report_export(&cert);
                            ctx.state = STATE_CERTIFICATE;
                        }
                        else
                        {
                            ctx.state = STATE_RANKING;
                        }
                        player_name[0] = '\0';
                        letter_count = 0;
                        name_error_msg = NULL;
                    }
                }
            }
            else if (IsKeyPressed(KEY_ESCAPE))
            {
                /* Cancela o registro e volta ao menu */
                player_name[0] = '\0';
                letter_count = 0;
                name_error_msg = NULL;
                ctx.state = STATE_MENU;
            }
        }
        else if (ctx.state == STATE_RANKING)
        {
            if (IsKeyPressed(KEY_M) || IsKeyPressed(KEY_ESCAPE))
            {
                ctx.state = STATE_MENU;
            }
        }
        else if (ctx.state == STATE_CERTIFICATE)
        {
            if (is_enter_pressed())
            {
                audio_play_key_ok();
                refresh_ranking_cache();
                ctx.state = STATE_RANKING;
            }
            else if (IsKeyPressed(KEY_M) || IsKeyPressed(KEY_ESCAPE))
            {
                ctx.state = STATE_MENU;
            }
        }

        /* Transicao suave: fade curto a cada troca de tela (PI2-252) */
        if (ctx.state != prev_state)
        {
            fade = 1.0f;
            prev_state = ctx.state;
        }
        else if (fade > 0.0f)
        {
            fade -= dt / FADE_TIME;
            if (fade < 0.0f)
                fade = 0.0f;
        }

        /* --- RENDER --- */
        BeginDrawing();
        ClearBackground(COLOR_BG);

        /* Camera / Screen Shake Offset */
        float shake_x = 0.0f;
        float shake_y = 0.0f;
        if (ctx.ui.shake_timer > 0.0f)
        {
            shake_x = (float)GetRandomValue((int)-ctx.ui.shake_intensity, (int)ctx.ui.shake_intensity);
            shake_y = (float)GetRandomValue((int)-ctx.ui.shake_intensity, (int)ctx.ui.shake_intensity);
        }

        Camera2D center_cam = {0};
        center_cam.offset = (Vector2){center_x, center_y};
        center_cam.target = (Vector2){0.0f, 0.0f};
        center_cam.rotation = 0.0f;
        center_cam.zoom = view_scale;

        if (ctx.state == STATE_TUTORIAL)
        {
            BeginMode2D(center_cam);
            tutorial_draw(&ctx.tutorial);
            EndMode2D();
        }
        else if (ctx.state == STATE_MENU)
        {
            BeginMode2D(center_cam);
            draw_gow_menu(&ctx, aura_art_tex, menu_selected, menu_timer);
            EndMode2D();
        }
        else if (ctx.state == STATE_SETTINGS)
        {
            BeginMode2D(center_cam);
            draw_gow_settings(&ctx, aura_art_tex, settings_selected, menu_timer);
            EndMode2D();
        }
        else if (ctx.state == STATE_RANKING)
        {
            BeginMode2D(center_cam);
            ui_draw_text_centered("=== RANKING DE ALINHAMENTO (TOP 10) ===", 50, 26, GOLD);

            /* Tabela em colunas fixas e centralizada (usando cache em memoria) */
            const int table_w = 480;
            const int col_pos = SCREEN_WIDTH / 2 - table_w / 2;
            const int col_name = col_pos + 52;
            const int col_pts_right = col_pos + table_w;
            for (int i = 0; i < g_cached_ranking_count; i++)
            {
                Color row_c = (i == 0) ? GOLD : ((i < 3) ? GREEN : RAYWHITE);
                int row_y = 105 + (i * 32);
                if (g_last_rank_valid && g_last_rank_result == i + 1)
                {
                    /* Destaca a pontuacao que acabou de ser registrada */
                    DrawRectangle(col_pos - 12, row_y - 5, table_w + 24, 30, (Color){0, 240, 255, 40});
                    DrawRectangleLines(col_pos - 12, row_y - 5, table_w + 24, 30, COLOR_PLAYER);
                    row_c = COLOR_PLAYER;
                }
                ui_draw_text(TextFormat("%02d.", i + 1), col_pos, row_y, 20, row_c);
                ui_draw_text(g_cached_ranking[i].name, col_name, row_y, 20, row_c);
                const char *pts = TextFormat("%06d PTS", g_cached_ranking[i].score);
                ui_draw_text(pts, col_pts_right - ui_measure_text(pts, 20), row_y, 20, row_c);
            }

            if (g_cached_ranking_count == 0)
            {
                ui_draw_text_centered("NENHUMA PONTUAÇÃO REGISTRADA", 200, 20, COLOR_TEXT_UNTYPED);
            }

            /* Confirmacao do registro feito agora (pontuacao registrada ou nao) */
            if (g_last_rank_valid)
            {
                const char *msg;
                Color msg_c;
                if (g_last_rank_result > 0)
                {
                    msg = TextFormat("PONTUAÇÃO REGISTRADA: %s - %d PTS (%dº LUGAR)",
                                     g_last_rank_name, g_last_rank_score, g_last_rank_result);
                    msg_c = COLOR_TEXT_TYPED;
                }
                else if (g_last_rank_result == 0)
                {
                    msg = TextFormat("%s - %d PTS: PONTUAÇÃO ABAIXO DO TOP 10, NÃO ENTROU NO RANKING",
                                     g_last_rank_name, g_last_rank_score);
                    msg_c = GOLD;
                }
                else
                {
                    msg = "ERRO: NÃO FOI POSSÍVEL GRAVAR O RANKING (bin/ranking.txt)";
                    msg_c = (Color){255, 80, 80, 255};
                }
                ui_draw_text_centered(msg, SCREEN_HEIGHT - 222, 18, msg_c);
            }

            /* Estatisticas agregadas das partidas (PI2-177) */
            const int box_w = 760;
            DrawRectangle(SCREEN_WIDTH / 2 - box_w / 2, SCREEN_HEIGHT - 185, box_w, 75, (Color){20, 24, 38, 255});
            DrawRectangleLines(SCREEN_WIDTH / 2 - box_w / 2, SCREEN_HEIGHT - 185, box_w, 75, COLOR_TYPING_BORDER);
            ui_draw_text_centered("ESTATÍSTICAS GERAIS DE AUDITORIA:", SCREEN_HEIGHT - 173, 16, COLOR_PLAYER);
            ui_draw_text_centered(TextFormat("Partidas: %d  |  Vitórias: %d (%d%%)  |  Precisão Média: %d%%  |  Recorde: %d",
                                             g_cached_stats.total_matches, g_cached_stats.victories, g_cached_stats.win_rate_pct,
                                             g_cached_stats.avg_accuracy_pct, g_cached_stats.highest_score),
                                  SCREEN_HEIGHT - 143, 16, RAYWHITE);

            ui_draw_text_centered("Pressione [M] ou [ESC] para voltar ao menu", SCREEN_HEIGHT - 75, 20, COLOR_TEXT_UNTYPED);
            EndMode2D();
        }
        else if (ctx.state == STATE_NAME_INPUT)
        {
            BeginMode2D(center_cam);
            ui_draw_text_centered("DIGITE SEU NOME PARA O RANKING:", SCREEN_HEIGHT / 2 - 60, 20, RAYWHITE);
            Color box_border = (name_error_msg != NULL) ? COLOR_TEXT_ERROR : RAYWHITE;
            DrawRectangle(SCREEN_WIDTH / 2 - 150, SCREEN_HEIGHT / 2 - 20, 300, 40, COLOR_TYPING_BG);
            DrawRectangleLines(SCREEN_WIDTH / 2 - 150, SCREEN_HEIGHT / 2 - 20, 300, 40, box_border);
            ui_draw_text(player_name, SCREEN_WIDTH / 2 - 140, SCREEN_HEIGHT / 2 - 10, 20, GREEN);
            /* Cursor piscando no fim do texto */
            if (((int)(GetTime() * 2.0)) % 2 == 0 && letter_count < MAX_NAME_LEN - 1)
            {
                int cx = SCREEN_WIDTH / 2 - 140 + ui_measure_text(player_name, 20) + 2;
                ui_draw_text("_", cx, SCREEN_HEIGHT / 2 - 10, 20, GREEN);
            }
            const char *counter = TextFormat("%d/%d", letter_count, MAX_NAME_LEN - 1);
            ui_draw_text(counter, SCREEN_WIDTH / 2 + 150 - ui_measure_text(counter, 16), SCREEN_HEIGHT / 2 + 26, 16,
                         (letter_count >= MAX_NAME_LEN - 1) ? COLOR_TEXT_CURRENT : COLOR_TEXT_UNTYPED);
            ui_draw_text_centered("[ENTER] Confirmar   |   [ESC] Cancelar", SCREEN_HEIGHT / 2 + 56, 18, COLOR_TEXT_UNTYPED);
            if (name_error_msg != NULL)
            {
                ui_draw_text_centered(name_error_msg, SCREEN_HEIGHT / 2 + 96, 18, COLOR_TEXT_ERROR);
            }
            EndMode2D();
        }
        else if (ctx.state == STATE_CERTIFICATE)
        {
            BeginMode2D(center_cam);
            report_draw_certificate(&cert, cert_exported);
            EndMode2D();
        }
        else
        {
            /* Entidades de combate com centralizacao + screen shake */
            Camera2D combat_cam = {0};
            combat_cam.offset = (Vector2){center_x, center_y};
            combat_cam.target = (Vector2){-shake_x, -shake_y};
            combat_cam.rotation = 0.0f;
            combat_cam.zoom = view_scale;

            BeginMode2D(combat_cam);
            ui_draw_arena_grid();
            if (ctx.state == STATE_COMBAT && (ctx.control_mode == CONTROL_MOUSE || IsMouseButtonDown(MOUSE_BUTTON_LEFT)))
            {
                /* Mira guia do cursor do mouse na arena */
                float mx = mouse_arena_pos.x;
                float my = mouse_arena_pos.y;
                if (mx >= (float)ARENA_MARGIN_X && mx <= (float)(SCREEN_WIDTH - ARENA_MARGIN_X) &&
                    my >= (float)ARENA_MARGIN_TOP && my <= (float)(SCREEN_HEIGHT - ARENA_MARGIN_BOTTOM))
                {
                    DrawCircleLines((int)mx, (int)my, 10.0f, (Color){0, 240, 255, 160});
                    DrawLine((int)mx - 14, (int)my, (int)mx + 14, (int)my, (Color){0, 240, 255, 130});
                    DrawLine((int)mx, (int)my - 14, (int)mx, (int)my + 14, (Color){0, 240, 255, 130});
                }
            }
            boss_draw(&ctx.boss);
            bullet_mgr_draw(&ctx.bullet_mgr);
            player_draw(&ctx.player);
            ui_draw_particles(&ctx.ui);
            ui_draw_floating_texts(&ctx.ui);
            EndMode2D();

            /* Elementos estaticos de HUD no canvas centralizado */
            BeginMode2D(center_cam);
            ui_draw_boss_hp(&ctx.boss);
            ui_draw_player_hp(&ctx.player);
            ui_draw_hud_stats(ctx.score, ctx.boss.alignment_pct);
            if (ctx.state == STATE_COMBAT)
            {
                ui_draw_typing_box(&ctx.typing_engine);
                draw_phase_banner(ctx.last_phase, ctx.phase_banner_timer);
            }
            else
            {
                /* Relatorio das telas finais (PI2-252 / issue #8) */
                int done = ctx.typing_engine.phrase_index;
                if (done > ctx.typing_engine.phrase_count)
                    done = ctx.typing_engine.phrase_count;
                EndReport report = {
                    .score = ctx.score,
                    .accuracy_pct = typing_engine_get_accuracy(&ctx.typing_engine),
                    .session_time = ctx.session_time,
                    .patches_done = done,
                    .patches_total = ctx.typing_engine.phrase_count,
                    .phase = boss_get_phase(&ctx.boss),
                    .rank_pos = g_end_rank_pos,
                    .input_ready = (ctx.end_screen_lock <= 0.0f)};
                if (ctx.state == STATE_GAME_OVER)
                    ui_draw_game_over(&report);
                else
                    ui_draw_victory(&report);
            }
            EndMode2D();
        }

        if (fade > 0.0f)
        {
            DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), (Color){0, 0, 0, (unsigned char)(fade * 200)});
        }

        EndDrawing();
    }

    UnloadTexture(aura_art_tex);
    audio_close();
    ui_unload_fonts();
    CloseWindow();
    return 0;
}