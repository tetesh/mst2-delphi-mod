#ifndef INSTALLER_IDENTITY_MATCH_H
#define INSTALLER_IDENTITY_MATCH_H

#include "json.h"

enum { IDENTITY_VALUE_LIMIT = 64, IDENTITY_FACTORY_VARIANT = 5, IDENTITY_FACTORY_REGION = 8,
       IDENTITY_COMPONENT_FIRST = IDENTITY_FACTORY_REGION + 1 };

static const struct {
    const char *key, *path;
} identity_fields[] = {
    {"manufacturer", "manufacturer"},
    {"family", "family"},
    {"firmware_train", "firmware_train"},
    {"mu_version", "mu_version"},
    {"variant_class", "variant_class"},
    {"factory_variant_id", "factory_variant_id"},
    {"region", "region"},
    {"brand", "brand"},
    {"factory_region", "factory_region"},
    {"IPL", "component_types.IPL"},
    {"BOOT1", "component_types.BOOT1"},
    {"BOOT2", "component_types.BOOT2"},
    {"VIP1", "component_types.VIP1"},
    {"VIP2", "component_types.VIP2"},
    {"DIAG", "component_types.DIAG"},
    {"STDB", "component_types.STDB"},
    {"STDF", "component_types.STDF"},
    {"EMB", "component_types.EMB"},
    {"HOME", "component_types.HOME"}
};
#define IDENTITY_FIELD_COUNT (sizeof(identity_fields) / sizeof(identity_fields[0]))

/* The loader reuses its JSON buffer across reads. Retain owned copies and use
 * empty slots for constraints that are absent or observations that are unavailable. */
typedef struct {
    char values[IDENTITY_FIELD_COUNT][IDENTITY_VALUE_LIMIT];
} IdentityMatch;

static int identity_read_value(const Json *json, int token, char value[IDENTITY_VALUE_LIMIT])
{
    const char *text = json_text(json, token);
    if (!text || !*text || json->tokens[token].length >= IDENTITY_VALUE_LIMIT)
        return 0;
    strcpy(value, text);
    return 1;
}

static const char *identity_read_base(const Json *json, int object, IdentityMatch *identity)
{
    size_t i;
    for (i = 0; i < IDENTITY_FACTORY_REGION; ++i) {
        int token = json_get(json, object, identity_fields[i].key);
        if (!identity_read_value(json, token, identity->values[i]))
            return identity_fields[i].path;
    }
    return NULL;
}

/* Parse all constraints before comparing observations. The underlying JSON
 * parser rejects duplicate object keys before either entry point gets here. */
static const char *identity_policy_read(const Json *json, IdentityMatch *policy)
{
    int target = json_get(json, 0, "target"), components = json_get(json, 0, "component_types");
    int factory = json_get(json, target, identity_fields[IDENTITY_FACTORY_REGION].key);
    int member, count = 0;
    const char *problem;
    memset(policy, 0, sizeof(*policy));
    if (target < 0 || json->tokens[target].type != J_OBJECT)
        return "target";
    if (json_get(json, 0, identity_fields[IDENTITY_FACTORY_REGION].key) >= 0)
        return "target.factory_region";
    problem = identity_read_base(json, target, policy);
    if (problem)
        return problem;
    for (member = target + 1; member < json->tokens[target].next;
         member = json->tokens[member + 1].next)
        ++count;
    if (count != IDENTITY_FACTORY_REGION + (factory >= 0))
        return "target";
    if (factory < 0 && components < 0)
        return NULL;
    if (!identity_read_value(json, factory, policy->values[IDENTITY_FACTORY_REGION]))
        return identity_fields[IDENTITY_FACTORY_REGION].path;
    if (components < 0 || json->tokens[components].type != J_OBJECT ||
        components + 1 == json->tokens[components].next)
        return "component_types";
    for (member = components + 1; member < json->tokens[components].next;
         member = json->tokens[member + 1].next) {
        size_t i;
        const char *key = json->tokens[member].text;
        for (i = IDENTITY_COMPONENT_FIRST; i < IDENTITY_FIELD_COUNT; ++i) {
            if (!strcmp(key, identity_fields[i].key))
                break;
        }
        if (i == IDENTITY_FIELD_COUNT)
            return "component_types";
        if (!identity_read_value(json, member + 1, policy->values[i]))
            return identity_fields[i].path;
    }
    return NULL;
}

static const char *identity_facts_read(const Json *json, IdentityMatch *facts)
{
    int components = json_get(json, 0, "component_types");
    const char *problem;
    size_t i;
    memset(facts, 0, sizeof(*facts));
    problem = identity_read_base(json, 0, facts);
    if (problem)
        return problem;
    for (i = IDENTITY_FACTORY_REGION; i < IDENTITY_FIELD_COUNT; ++i) {
        int object = i < IDENTITY_COMPONENT_FIRST ? 0 : components;
        int token = json_get(json, object, identity_fields[i].key);
        identity_read_value(json, token, facts->values[i]);
    }
    return NULL;
}

static size_t identity_policy_mismatch(const IdentityMatch *policy, const IdentityMatch *facts)
{
    size_t i;
    for (i = 0; i < IDENTITY_FIELD_COUNT; ++i) {
        if (policy->values[i][0] && strcmp(policy->values[i], facts->values[i]) != 0)
            break;
    }
    return i;
}

#endif
