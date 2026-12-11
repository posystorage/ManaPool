/* Generated from device-card-defaults.json. */
static const char *const alias_choices_0[] = {"balance.CNY.total_balance", NULL};
static const char *const alias_choices_1[] = {"balance.CNY.granted_balance", NULL};
static const char *const alias_choices_2[] = {"balance.CNY.topped_up_balance", NULL};
static const char *const alias_choices_3[] = {"quota.3p-5h", "quota.3p_3a5h", "quota.claude-5h", "quota.claude_3a5h", NULL};
static const char *const alias_choices_4[] = {"quota.3p-weekly", "quota.3p_3aweekly", "quota.claude-weekly", "quota.claude_3aweekly", NULL};
static const char *const alias_choices_5[] = {"quota.gemini-5h", "quota.gemini_3a5h", NULL};
static const char *const alias_choices_6[] = {"quota.gemini-weekly", "quota.gemini_3aweekly", NULL};
static const char *const alias_choices_7[] = {"general.primary_window", "general.secondary_window", "general.5h", NULL};
static const char *const alias_choices_8[] = {"general.primary_window", "general.secondary_window", "general.week", NULL};
static const char *const alias_choices_9[] = {"credits.5h", "tokens.5h", NULL};
static const char *const alias_choices_10[] = {"cost.USD", NULL};
static const char *const alias_choices_11[] = {"credits.week", "tokens.week", NULL};

static const card_default_alias_t device_aliases[] = {
    {"aqm:balance:total", alias_choices_0, "balance.", ".total_balance", 0},
    {"aqm:balance:granted", alias_choices_1, "balance.", ".granted_balance", 0},
    {"aqm:balance:topped", alias_choices_2, "balance.", ".topped_up_balance", 0},
    {"aqm:antigravity:claude-5h", alias_choices_3, NULL, NULL, 0},
    {"aqm:antigravity:claude-week", alias_choices_4, NULL, NULL, 0},
    {"aqm:antigravity:gemini-5h", alias_choices_5, NULL, NULL, 0},
    {"aqm:antigravity:gemini-week", alias_choices_6, NULL, NULL, 0},
    {"aqm:codex:5h", alias_choices_7, NULL, NULL, 18000},
    {"aqm:codex:week", alias_choices_8, NULL, NULL, 604800},
    {"aqm:glm:5h", alias_choices_9, NULL, NULL, 0},
    {"aqm:openai:cost", alias_choices_10, "cost.", "", 0},
    {"aqm:glm:week", alias_choices_11, NULL, NULL, 0},
};
