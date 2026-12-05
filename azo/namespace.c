#define __AZO_NAMESPACE_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2021
*/

#include <stdlib.h>

#include <arikkei/arikkei-utils.h>

#include <az/boxed-value.h>
#include <az/string.h>
#include <az/extend.h>

#include <azo/namespace.h>

static void namespace_class_init (AZONamespaceClass *klass);
static void namespace_init (AZONamespaceClass *klass, AZONamespace *nspace);

static uint64_t namespace_get_size (const AZCollectionImplementation *coll_impl, AZCollection *coll_inst);
static unsigned int namespace_contains (const AZCollectionImplementation *coll_impl, AZCollection *coll_inst, const AZImplementation *impl, const void *inst);
static const AZImplementation *namespace_get_element (const AZCollectionImplementation *coll_impl, AZCollection *coll_inst, const AZValue *iter, AZValue *val, unsigned int size);

static const AZImplementation *namespace_get_key (const AZMapImplementation *map_impl, AZMap *map_inst, const AZValue *iter, AZValue *val, unsigned int size);
static unsigned int namespace_contains_key (const AZMapImplementation *map_impl, AZMap *map_inst, const AZImplementation *key_impl, const void *key_inst);

const AZImplementation *namespace_lookup (const AZAttribDictImplementation *attrd_impl, AZAttribDict *attrd_inst, const AZString *key, AZValue *val, int size, unsigned int *flags);

int namespace_set (const AZAttribDictImplementation *attrd_impl, AZAttribDict *attrd_inst, AZString *key, const AZImplementation *impl, void *inst, unsigned int flags);

static unsigned int azo_namespace_type = 0;
static AZONamespaceClass *azo_namespace_class;

unsigned int
azo_namespace_get_type (void)
{
	if (!azo_namespace_type) {
		az_register_type (&azo_namespace_type, (const unsigned char *) "AZONamespace", AZ_TYPE_BLOCK, sizeof (AZONamespaceClass), sizeof (AZONamespace), AZ_FLAG_ZERO_MEMORY | AZ_FLAG_FINAL, 1, 0,
			(void (*) (AZClass *)) namespace_class_init,
			(void (*) (const AZImplementation *, void *)) namespace_init,
			NULL);
		azo_namespace_class = (AZONamespaceClass *) az_type_get_class (azo_namespace_type);
	}
	return azo_namespace_type;
}

static void
namespace_class_init (AZONamespaceClass *klass)
{
	az_class_declare_interface ((AZClass *) klass, 0, AZ_TYPE_ATTRIBUTE_DICT, ARIKKEI_OFFSET (AZONamespaceClass, attrd_impl), 0);
	klass->attrd_impl.map_impl.collection_impl.get_size = namespace_get_size;
	klass->attrd_impl.map_impl.collection_impl.contains = namespace_contains;
	klass->attrd_impl.map_impl.collection_impl.get_element = namespace_get_element;

	klass->attrd_impl.map_impl.get_key = namespace_get_key;
	klass->attrd_impl.map_impl.contains_key = namespace_contains_key;
	klass->attrd_impl.lookup = namespace_lookup;
	klass->attrd_impl.set = namespace_set;
}

static void
namespace_init (AZONamespaceClass *klass, AZONamespace *nspace)
{
	nspace->allocated_size = 32;
	nspace->entries = (AZONamespaceEntry *) malloc (nspace->allocated_size * sizeof (AZONamespaceEntry));
}

static uint64_t
namespace_get_size(const AZCollectionImplementation *coll_impl, AZCollection *coll_inst)
{
	AZONamespace *nspace = (AZONamespace *) coll_inst;
	return nspace->size;
}

static unsigned int
namespace_contains (const AZCollectionImplementation *coll_impl, AZCollection *coll_inst, const AZImplementation *impl, const void *inst)
{
	unsigned int i;
	AZONamespace *nspace = (AZONamespace *) coll_inst;
	for (i = 0; i < nspace->size; i++) {
		if (nspace->entries[i].val.impl != impl) continue;
		if (az_value_is_identical_to_inst (impl, &nspace->entries[i].val.v, impl, inst)) return 1;
	}
	return 0;
}

static const AZImplementation *
namespace_get_key (const AZMapImplementation *map_impl, AZMap *map_inst, const AZValue *iter, AZValue *val, unsigned int size)
{
	AZONamespace *nspace = (AZONamespace *) map_inst;
	uint32_t idx = iter->uint32_v;
	az_value_set_reference(val, &nspace->entries[idx].key->reference);
	return (AZImplementation *) &AZStringKlass;
}

static unsigned int
namespace_contains_key (const AZMapImplementation *map_impl, AZMap *map_inst, const AZImplementation *key_impl, const void *key_inst)
{
	arikkei_return_val_if_fail (AZ_IMPL_TYPE(key_impl) == AZ_TYPE_STRING, 0);
	AZONamespace *nspace = (AZONamespace *) map_inst;
	for (unsigned int i = 0; i < nspace->size; i++) {
		if (nspace->entries[i].key == key_inst) return 1;
	}
	return 0;
}

static const AZImplementation *
namespace_get_element (const AZCollectionImplementation *coll_impl, AZCollection *coll_inst, const AZValue *iter, AZValue *val, unsigned int size)
{
	AZONamespace *nspace = (AZONamespace *) coll_inst;
	uint32_t idx = iter->uint32_v;
	{
		const AZImplementation *result;
		if (az_value_copy (nspace->entries[idx].val.impl, &result, val, size, &nspace->entries[idx].val.v) != AZ_OK) return NULL;
		return result;
	};
}

const AZImplementation *
namespace_lookup (const AZAttribDictImplementation *attrd_impl, AZAttribDict *attrd_inst, const AZString *key, AZValue *val, int size, unsigned int *flags)
{
	unsigned int i;
	AZONamespace *nspace = (AZONamespace *) attrd_inst;
	for (i = 0; i < nspace->size; i++) {
		if (nspace->entries[i].key == key) {
			*flags = nspace->entries[i].flags;
			{
		const AZImplementation *result;
		if (az_value_copy (nspace->entries[i].val.impl, &result, val, size, &nspace->entries[i].val.v) != AZ_OK) return NULL;
		return result;
	}
		}
	}
	*flags = 0;
	return 0;
}

int
namespace_set (const AZAttribDictImplementation *attrd_impl, AZAttribDict *attrd_inst, AZString *key, const AZImplementation *impl, void *inst, unsigned int flags)
{
	unsigned int i;
	AZONamespace *nspace = (AZONamespace *) attrd_inst;
	for (i = 0; i < nspace->size; i++) {
		/* Definitions are final once set */
		if (nspace->entries[i].key == key) return AZ_VALUE_IS_FINAL;
	}
	if (nspace->size >= nspace->allocated_size) {
		nspace->allocated_size = nspace->allocated_size << 1;
		nspace->entries = (AZONamespaceEntry *) realloc (nspace->entries, nspace->allocated_size * sizeof (AZONamespaceEntry));
	}
	AZPackedValue nval = {0};
	if (az_packed_value_set (&nval, impl, inst) != AZ_OK) return AZ_OUT_OF_MEMORY;
	az_string_ref (key);
	nspace->entries[nspace->size].key = key;
	nspace->entries[nspace->size].flags = flags;
	nspace->entries[nspace->size].val = nval;
	nspace->size += 1;
	return AZ_OK;
}

const AZImplementation *
azo_namespace_lookup(AZONamespace *nspace, const AZString *key, AZValue *val, unsigned int size)
{
	unsigned int flags;
	return az_attrib_dict_lookup(&azo_namespace_class->attrd_impl, (AZAttribDict *) nspace, key, val, size, &flags);
}

int
azo_namespace_define (AZONamespace *nspace, AZString *key, const AZImplementation *impl, void *inst)
{
	return az_attrib_dict_set (&azo_namespace_class->attrd_impl, (AZAttribDict *) nspace, key, impl, inst, AZ_ATTRIB_ARRAY_IS_FINAL);
}

int
azo_namespace_define_by_str (AZONamespace *nspace, const unsigned char *key, const AZImplementation *impl, void *inst)
{
	AZString *str = az_string_new (key);
	int result = azo_namespace_define (nspace, str, impl, inst);
	az_string_unref (str);
	return result;
}

int
azo_namespace_define_by_type (AZONamespace *nspace, AZString *key, unsigned int type, void *inst)
{
	return azo_namespace_define (nspace, key, (const AZImplementation *) az_type_get_class (type), inst);
}

int
azo_namespace_define_by_str_type (AZONamespace *nspace, const unsigned char *key, unsigned int type, void *inst)
{
	return azo_namespace_define_by_str (nspace, key, ( const AZImplementation *) az_type_get_class (type), inst);
}

int
azo_namespace_define_class (AZONamespace *nspace, AZString *key, unsigned int type)
{
	return azo_namespace_define_by_type (nspace, key, AZ_TYPE_CLASS, az_type_get_class (type));
}

int
azo_namespace_define_class_by_str (AZONamespace *nspace, const unsigned char *key, unsigned int type)
{
	return azo_namespace_define_by_str_type (nspace, key, AZ_TYPE_CLASS, az_type_get_class (type));
}
