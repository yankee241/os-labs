#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/random.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#define WORK_COUNT       5
#define MAX_ACTIVE_WORKS 2
#define MIN_STAGES       2
#define MAX_STAGES       5
#define MIN_STAGE_MS     1000
#define MAX_STAGE_MS     3000

struct lab_work {
    struct work_struct work;
    unsigned int id;
    unsigned int stages;
    unsigned int stage_ms;
    unsigned int completed;
    bool cancelled;
};

static struct workqueue_struct *queue;
static struct lab_work *works[WORK_COUNT];
static atomic_t stop_requested = ATOMIC_INIT(0);

static void lab_work_handler(struct work_struct *work)
{
    struct lab_work *item;
    unsigned int stage;

    item = container_of(work, struct lab_work, work);

    if (atomic_read(&stop_requested)) {
        item->cancelled = true;
        pr_info("tsulab: work %u cancelled before start (0/%u stages)\n",
                item->id, item->stages);
        return;
    }

    pr_info("tsulab: work %u started (%u stages, %u ms per stage)\n",
            item->id, item->stages, item->stage_ms);

    for (stage = 0; stage < item->stages; ++stage) {
        if (atomic_read(&stop_requested)) {
            item->cancelled = true;
            pr_info("tsulab: work %u cancelled after %u/%u stages\n",
                    item->id, item->completed, item->stages);
            return;
        }

        pr_info("tsulab: work %u: stage %u/%u\n",
                item->id, stage + 1, item->stages);
        msleep(item->stage_ms);
        item->completed = stage + 1;
    }

    pr_info("tsulab: work %u finished (%u/%u stages)\n",
            item->id, item->completed, item->stages);
}

static int __init tsulab_init(void)
{
    unsigned int i;

    atomic_set(&stop_requested, 0);

    queue = alloc_workqueue("tsulab_queue", WQ_UNBOUND, MAX_ACTIVE_WORKS);
    if (!queue)
        return -ENOMEM;

    for (i = 0; i < WORK_COUNT; ++i) {
        struct lab_work *item;

        item = kzalloc(sizeof(*item), GFP_KERNEL);
        if (!item) {
            while (i-- > 0) {
                kfree(works[i]);
                works[i] = NULL;
            }
            destroy_workqueue(queue);
            queue = NULL;
            return -ENOMEM;
        }

        item->id = i + 1;
        item->stages = MIN_STAGES +
                       (get_random_u32() % (MAX_STAGES - MIN_STAGES + 1));
        item->stage_ms = MIN_STAGE_MS +
                         (get_random_u32() % (MAX_STAGE_MS - MIN_STAGE_MS + 1));
        INIT_WORK(&item->work, lab_work_handler);
        works[i] = item;
    }

    for (i = 0; i < WORK_COUNT; ++i)
        queue_work(queue, &works[i]->work);

    pr_info("tsulab: module loaded, queued %u works (max_active=%u)\n",
            WORK_COUNT, MAX_ACTIVE_WORKS);
    return 0;
}

static void __exit tsulab_exit(void)
{
    unsigned int i;
    unsigned int completed_count = 0;
    unsigned int cancelled_count = 0;

    atomic_set(&stop_requested, 1);

    for (i = 0; i < WORK_COUNT; ++i) {
        if (!works[i])
            continue;

        if (cancel_work_sync(&works[i]->work))
            works[i]->cancelled = true;
    }

    flush_workqueue(queue);

    for (i = 0; i < WORK_COUNT; ++i) {
        if (!works[i])
            continue;

        if (works[i]->cancelled) {
            cancelled_count++;
            pr_info("tsulab: summary: work %u cancelled (%u/%u stages)\n",
                    works[i]->id, works[i]->completed, works[i]->stages);
        } else {
            completed_count++;
            pr_info("tsulab: summary: work %u completed (%u/%u stages)\n",
                    works[i]->id, works[i]->completed, works[i]->stages);
        }

        kfree(works[i]);
        works[i] = NULL;
    }

    destroy_workqueue(queue);
    queue = NULL;

    pr_info("tsulab: module unloaded (%u completed, %u cancelled)\n",
            completed_count, cancelled_count);
}

module_init(tsulab_init);
module_exit(tsulab_exit);
MODULE_LICENSE("GPL");
