#pragma once

typedef struct CompositeApiResolver CompositeApiResolver;
typedef struct ElfApiInterface ElfApiInterface;

const ElfApiInterface* composite_api_resolver_get(CompositeApiResolver* resolver);
