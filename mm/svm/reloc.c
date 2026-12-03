// SPDX-License-Identifier: GPL-2.0-only

#include <linux/errno.h>
#include <linux/limits.h>
#include <linux/minmax.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/svm_reloc.h>

struct svm_reloc_binding {
	unsigned long pa;
	unsigned long end;
	unsigned long va;
};

struct svm_reloc_reservation {
	unsigned long pa;
	unsigned long end;
};

struct svm_reloc {
	struct svm_reloc_binding *bindings;
	struct svm_reloc_reservation *reserved;
	unsigned int nr_bindings;
	unsigned int nr_reserved;
	unsigned int limit;
};

/* A counting pass and an emitting pass use the same normalization rules. */
struct svm_reloc_builder {
	struct svm_reloc_binding *rows;
	struct svm_reloc_binding last;
	unsigned int count;
	unsigned int limit;
};

static int svm_reloc_end(unsigned long start, unsigned long size,
			 unsigned long *end)
{
	if (!size)
		return -EINVAL;
	if (check_add_overflow(start, size, end))
		return -EOVERFLOW;
	return 0;
}

int svm_reloc_create(unsigned int limit, gfp_t gfp, struct svm_reloc **result)
{
	struct svm_reloc *reloc;

	if (!result || !limit || limit > SVM_RELOC_MAX_INTERVALS)
		return -EINVAL;
	reloc = kzalloc_obj(*reloc, gfp);
	if (!reloc)
		return -ENOMEM;
	reloc->limit = limit;
	*result = reloc;
	return 0;
}

void svm_reloc_destroy(struct svm_reloc *reloc)
{
	if (!reloc)
		return;
	kfree(reloc->bindings);
	kfree(reloc->reserved);
	kfree(reloc);
}

int svm_reloc_clone(const struct svm_reloc *src, gfp_t gfp,
		    struct svm_reloc **result)
{
	struct svm_reloc *copy;
	int ret;

	if (!src || !result)
		return -EINVAL;
	ret = svm_reloc_create(src->limit, gfp, &copy);
	if (ret)
		return ret;
	if (src->nr_bindings) {
		copy->bindings = kmemdup_array(src->bindings, src->nr_bindings,
					       sizeof(*src->bindings), gfp);
		if (!copy->bindings)
			goto no_memory;
	}
	if (src->nr_reserved) {
		copy->reserved = kmemdup_array(src->reserved, src->nr_reserved,
					       sizeof(*src->reserved), gfp);
		if (!copy->reserved)
			goto no_memory;
	}
	copy->nr_bindings = src->nr_bindings;
	copy->nr_reserved = src->nr_reserved;
	*result = copy;
	return 0;

no_memory:
	svm_reloc_destroy(copy);
	return -ENOMEM;
}

int svm_reloc_reserved_overlap(const struct svm_reloc *reloc, unsigned long pa,
			       unsigned long size)
{
	unsigned long end;
	unsigned int i;
	int ret;

	ret = svm_reloc_end(pa, size, &end);
	if (ret)
		return ret;
	if (!reloc)
		return 0;
	for (i = 0; i < reloc->nr_reserved; i++) {
		if (reloc->reserved[i].pa >= end)
			break;
		if (reloc->reserved[i].end > pa)
			return 1;
	}
	return 0;
}

int svm_reloc_resolve(const struct svm_reloc *reloc, unsigned long pa,
		      unsigned long size, unsigned long *va)
{
	unsigned long end, pos = pa, canonical = 0;
	unsigned int i;
	int ret;

	if (!va)
		return -EINVAL;
	ret = svm_reloc_end(pa, size, &end);
	if (ret)
		return ret;
	if (!reloc)
		return -ENOENT;
	for (i = 0; i < reloc->nr_bindings && pos < end; i++) {
		const struct svm_reloc_binding *row = &reloc->bindings[i];
		unsigned long mapped;

		if (row->end <= pos)
			continue;
		if (row->pa > pos)
			break;
		mapped = row->va + (pos - row->pa);
		if (pos == pa) {
			canonical = mapped;
			if (size > ULONG_MAX - canonical)
				return -EOVERFLOW;
		} else if (mapped != canonical + (pos - pa)) {
			return -ENOTUNIQ;
		}
		pos = min(end, row->end);
	}
	if (pos != end)
		return svm_reloc_reserved_overlap(reloc, pa, size) ?
			-ESTALE : -ENOENT;
	*va = canonical;
	return 0;
}

static int svm_reloc_append(struct svm_reloc_builder *builder,
			    struct svm_reloc_binding row)
{
	if (builder->count && row.pa <= builder->last.end) {
		unsigned long mapped = builder->last.va +
					(row.pa - builder->last.pa);

		if (mapped == row.va) {
			builder->last.end = max(builder->last.end, row.end);
			if (builder->rows)
				builder->rows[builder->count - 1] = builder->last;
			return 0;
		}
		if (row.pa < builder->last.end)
			return -ENOTUNIQ;
	}
	if (builder->count == builder->limit)
		return -ENOSPC;
	builder->last = row;
	if (builder->rows)
		builder->rows[builder->count] = row;
	builder->count++;
	return 0;
}

/* All overlapping rows are checked, including rows after a compatible first. */
static int svm_reloc_check_add(const struct svm_reloc *reloc,
			       struct svm_reloc_binding added)
{
	unsigned int i, j = 0;

	for (i = 0; i < reloc->nr_bindings; i++) {
		const struct svm_reloc_binding *row = &reloc->bindings[i];
		unsigned long pa = max(added.pa, row->pa);

		if (pa >= min(added.end, row->end))
			continue;
		if (row->va + (pa - row->pa) != added.va + (pa - added.pa))
			return -ENOTUNIQ;
	}
	for (i = 0; i < reloc->nr_reserved; i++) {
		unsigned long pos = max(added.pa, reloc->reserved[i].pa);
		unsigned long end = min(added.end, reloc->reserved[i].end);

		while (pos < end && j < reloc->nr_bindings) {
			const struct svm_reloc_binding *row = &reloc->bindings[j];

			if (row->end <= pos) {
				j++;
				continue;
			}
			if (row->pa > pos)
				break;
			pos = min(end, row->end);
		}
		if (pos < end)
			return -ESTALE;
	}
	return 0;
}

static int svm_reloc_build_add(const struct svm_reloc *reloc,
			       struct svm_reloc_binding added,
			       struct svm_reloc_builder *builder)
{
	unsigned int i = 0;
	bool inserted = false;
	int ret;

	while (i < reloc->nr_bindings || !inserted) {
		struct svm_reloc_binding row;

		if (!inserted && (i == reloc->nr_bindings ||
				  added.pa <= reloc->bindings[i].pa)) {
			row = added;
			inserted = true;
		} else {
			row = reloc->bindings[i++];
		}
		ret = svm_reloc_append(builder, row);
		if (ret)
			return ret;
	}
	return 0;
}

static unsigned int svm_reloc_build_reserved(const struct svm_reloc *reloc,
					     struct svm_reloc_reservation added,
				struct svm_reloc_reservation *rows)
{
	struct svm_reloc_reservation last = {};
	unsigned int i = 0, count = 0;
	bool inserted = false;

	while (i < reloc->nr_reserved || !inserted) {
		struct svm_reloc_reservation row;

		if (!inserted && (i == reloc->nr_reserved ||
				  added.pa <= reloc->reserved[i].pa)) {
			row = added;
			inserted = true;
		} else {
			row = reloc->reserved[i++];
		}
		if (count && row.pa <= last.end) {
			last.end = max(last.end, row.end);
		} else {
			last = row;
			count++;
		}
		if (rows)
			rows[count - 1] = last;
	}
	return count;
}

int svm_reloc_reserve(struct svm_reloc *reloc, unsigned long pa,
		      unsigned long size, gfp_t gfp)
{
	struct svm_reloc_reservation added = { .pa = pa }, *reserved;
	unsigned int count;
	int ret;

	if (!reloc)
		return -EINVAL;
	ret = svm_reloc_end(pa, size, &added.end);
	if (ret)
		return ret;
	count = svm_reloc_build_reserved(reloc, added, NULL);
	if (count > reloc->limit)
		return -ENOSPC;
	reserved = kmalloc_array(count, sizeof(*reserved), gfp);
	if (!reserved)
		return -ENOMEM;
	svm_reloc_build_reserved(reloc, added, reserved);
	kfree(reloc->reserved);
	reloc->reserved = reserved;
	reloc->nr_reserved = count;
	return 0;
}

int svm_reloc_add(struct svm_reloc *reloc, unsigned long pa, unsigned long va,
		  unsigned long size, gfp_t gfp)
{
	struct svm_reloc_binding added = { .pa = pa, .va = va };
	struct svm_reloc_reservation reservation, *reserved;
	struct svm_reloc_builder builder = {};
	unsigned long va_end;
	unsigned int nr_reserved;
	int ret;

	if (!reloc)
		return -EINVAL;
	ret = svm_reloc_end(pa, size, &added.end);
	if (ret)
		return ret;
	ret = svm_reloc_end(va, size, &va_end);
	if (ret)
		return ret;
	ret = svm_reloc_check_add(reloc, added);
	if (ret)
		return ret;
	builder.limit = reloc->limit;
	ret = svm_reloc_build_add(reloc, added, &builder);
	if (ret)
		return ret;
	reservation.pa = pa;
	reservation.end = added.end;
	nr_reserved = svm_reloc_build_reserved(reloc, reservation, NULL);
	if (nr_reserved > reloc->limit)
		return -ENOSPC;
	builder.rows = kmalloc_array(builder.count, sizeof(*builder.rows), gfp);
	if (!builder.rows)
		return -ENOMEM;
	reserved = kmalloc_array(nr_reserved, sizeof(*reserved), gfp);
	if (!reserved) {
		kfree(builder.rows);
		return -ENOMEM;
	}
	builder.count = 0;
	svm_reloc_build_add(reloc, added, &builder);
	svm_reloc_build_reserved(reloc, reservation, reserved);
	kfree(reloc->bindings);
	kfree(reloc->reserved);
	reloc->bindings = builder.rows;
	reloc->nr_bindings = builder.count;
	reloc->reserved = reserved;
	reloc->nr_reserved = nr_reserved;
	return 0;
}

struct svm_reloc_change {
	unsigned long old_va;
	unsigned long old_end;
	unsigned long new_va;
	unsigned long new_end;
	unsigned long keep_end;
	bool move;
};

static unsigned long svm_reloc_next_cut(unsigned long pos, unsigned long end,
					const struct svm_reloc_change *change)
{
	unsigned long cuts[] = { change->old_va, change->old_end,
		change->keep_end, change->new_va, change->new_end };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cuts); i++)
		if (cuts[i] > pos)
			end = min(end, cuts[i]);
	return end;
}

static int svm_reloc_build_change(const struct svm_reloc *reloc,
				  const struct svm_reloc_change *change,
				 struct svm_reloc_builder *builder)
{
	unsigned int i;

	for (i = 0; i < reloc->nr_bindings; i++) {
		const struct svm_reloc_binding *row = &reloc->bindings[i];
		unsigned long pos = row->va;
		unsigned long end = row->va + (row->end - row->pa);

		while (pos < end) {
			unsigned long next = svm_reloc_next_cut(pos, end, change);
			struct svm_reloc_binding piece = {
				.pa = row->pa + (pos - row->va),
				.end = row->pa + (next - row->va),
				.va = pos,
			};
			bool old = pos >= change->old_va && pos < change->old_end;
			bool dest = pos >= change->new_va && pos < change->new_end;
			int ret;

			if (old && change->move && pos < change->keep_end) {
				piece.va = change->new_va + (pos - change->old_va);
			} else if (old || (change->move && dest)) {
				pos = next;
				continue;
			}
			ret = svm_reloc_append(builder, piece);
			if (ret)
				return ret;
			pos = next;
		}
	}
	return 0;
}

static int svm_reloc_change(struct svm_reloc *reloc,
			    const struct svm_reloc_change *change, gfp_t gfp)
{
	struct svm_reloc_builder builder = { .limit = reloc->limit };
	int ret;

	ret = svm_reloc_build_change(reloc, change, &builder);
	if (ret)
		return ret;
	if (builder.count) {
		builder.rows = kmalloc_array(builder.count,
					     sizeof(*builder.rows), gfp);
		if (!builder.rows)
			return -ENOMEM;
	}
	builder.count = 0;
	svm_reloc_build_change(reloc, change, &builder);
	kfree(reloc->bindings);
	reloc->bindings = builder.rows;
	reloc->nr_bindings = builder.count;
	return 0;
}

int svm_reloc_retire(struct svm_reloc *reloc, unsigned long va,
		     unsigned long size, gfp_t gfp)
{
	struct svm_reloc_change change = { .old_va = va };
	int ret;

	if (!reloc)
		return -EINVAL;
	ret = svm_reloc_end(va, size, &change.old_end);
	if (ret)
		return ret;
	return svm_reloc_change(reloc, &change, gfp);
}

int svm_reloc_move(struct svm_reloc *reloc, unsigned long old_va,
		   unsigned long old_size, unsigned long new_va,
		   unsigned long new_size, gfp_t gfp)
{
	struct svm_reloc_change change = {
		.old_va = old_va,
		.new_va = new_va,
		.move = true,
	};
	int ret;

	if (!reloc)
		return -EINVAL;
	ret = svm_reloc_end(old_va, old_size, &change.old_end);
	if (ret)
		return ret;
	ret = svm_reloc_end(new_va, new_size, &change.new_end);
	if (ret)
		return ret;
	if (old_va != new_va && old_va < change.new_end &&
	    new_va < change.old_end)
		return -EINVAL;
	change.keep_end = old_va + min(old_size, new_size);
	return svm_reloc_change(reloc, &change, gfp);
}
