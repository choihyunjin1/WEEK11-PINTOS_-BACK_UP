/* vm.c: Generic interface for virtual memory objects. */

#include "threads/malloc.h"

/* pg_round_down()을 쓰기 위해 필요하다.
   SPT는 주소를 page 단위, 즉 4KB 시작 주소 기준으로 저장한다. */
#include "threads/vaddr.h"
#include "threads/mmu.h"

#include "vm/vm.h"
#include "vm/inspect.h"

/* Initializes the virtual memory subsystem by invoking each subsystem's
 * intialize codes. */
void
vm_init (void) {
	vm_anon_init ();
	vm_file_init ();
#ifdef EFILESYS  /* For project 4 */
	pagecache_init ();
#endif
	register_inspect_intr ();
	/* DO NOT MODIFY UPPER LINES. */
	/* TODO: Your code goes here. */
}

/* Get the type of the page. This function is useful if you want to know the
 * type of the page after it will be initialized.
 * This function is fully implemented now. */
enum vm_type
page_get_type (struct page *page) {
	int ty = VM_TYPE (page->operations->type);
	switch (ty) {
		case VM_UNINIT:
			return VM_TYPE (page->uninit.type);
		default:
			return ty;
	}
}

/* Helpers */
static struct frame *vm_get_victim (void);
static bool vm_do_claim_page (struct page *page);
static struct frame *vm_evict_frame (void);

/* SPT hash table에서 struct page를 page->va 기준으로 hash하기 위한 함수다. */
static uint64_t page_hash (const struct hash_elem *e, void *aux UNUSED);

/* SPT hash table에서 두 struct page를 page->va 기준으로 비교하기 위한 함수다. */
static bool page_less (const struct hash_elem *a,
		const struct hash_elem *b, void *aux UNUSED);

/* Create the pending page object with initializer. If you want to create a
 * page, do not create it directly and make it through this function or
 * `vm_alloc_page`. */
bool
vm_alloc_page_with_initializer (enum vm_type type, void *upage, bool writable,
		vm_initializer *init, void *aux) {

	ASSERT (VM_TYPE(type) != VM_UNINIT)

	struct supplemental_page_table *spt = &thread_current ()->spt;
	bool (*page_initializer) (struct page *, enum vm_type, void *) = NULL;

	struct page *page;

		/* SPT는 page 단위 주소를 key로 쓴다.
	   예: 0x401234 -> 0x401000 */
	upage = pg_round_down (upage);

	/* 이미 같은 가상 page가 SPT에 있으면 중복 등록이므로 실패한다. */
	/* Check wheter the upage is already occupied or not. */
	if (spt_find_page (spt, upage) == NULL) {
		/* TODO: Create the page, fetch the initialier according to the VM type,
		 * TODO: and then create "uninit" page struct by calling uninit_new. You
		 * TODO: should modify the field after calling the uninit_new. */
				/* 최종 page 타입에 맞는 initializer를 고른다.
		   지금 당장 ANON/FILE page로 만드는 게 아니라,
		   첫 page fault 때 이 함수가 호출되어 실제 타입으로 바뀐다. */
		switch (VM_TYPE (type)) {
		case VM_ANON:
			page_initializer = anon_initializer;
			break;
		case VM_FILE:
			page_initializer = file_backed_initializer;
			break;
		default:
			goto err;
		}

		/* struct page는 가상 page의 설명서다.
		   아직 실제 RAM frame을 할당하는 단계는 아니다. */
		page = malloc (sizeof *page);
		if (page == NULL)
			goto err;

		/* 일단 VM_UNINIT page로 만든다.
		   init과 aux는 나중에 page fault가 났을 때 실제 내용을 채우는 데 사용된다. */
		uninit_new (page, upage, init, type, aux, page_initializer);

		/* page 공통 정보를 저장한다.
		   canwrite는 네가 정한 이름이므로 writable 대신 이 이름을 계속 쓴다. */
		page->canwrite = writable;
		page->owner = thread_current ();
		/* TODO: Insert the page into the spt. */
		/* 현재 process의 SPT에 page를 등록한다. */
		if (spt_insert_page (spt, page))
			return true;

		/* SPT 등록에 실패하면 malloc한 page를 회수한다. */
		free (page);
		
	}
err:
	return false;
}

/* Find VA from spt and return page. On error, return NULL. */
struct page *
spt_find_page (struct supplemental_page_table *spt, void *va) {
	struct page key;          /* 검색용 임시 page다. 실제 SPT에 넣지는 않는다. */
	struct hash_elem *e;      /* hash_find() 결과를 받을 포인터다. */

	/* SPT가 없거나, 초기화되지 않았거나, 주소가 NULL이면 찾을 수 없다. */
	if (spt == NULL || !spt->initialized || va == NULL)
		return NULL;

	/* 가상 메모리는 page 단위로 관리한다.
	   0x401234가 들어오면 0x401000으로 바꿔서 찾는다. */
	key.va = pg_round_down (va);

	/* SPT hash table에서 key.va와 같은 page를 찾는다. */
	e = hash_find (&spt->pages, &key.hash_elem);

	/* 찾은 hash_elem을 다시 struct page로 되돌려 반환한다. */
	return e != NULL ? hash_entry (e, struct page, hash_elem) : NULL;
}

/* Insert PAGE into spt with validation. */
bool
spt_insert_page (struct supplemental_page_table *spt, struct page *page) {
	/* SPT나 page가 없으면 넣을 수 없다.
	   SPT가 초기화되지 않은 상태에서도 넣으면 안 된다. */
	if (spt == NULL || page == NULL || !spt->initialized)
		return false;

	/* hash_insert()는 중복 key가 없으면 NULL을 반환한다.
	   즉, NULL이면 insert 성공이다. */
	return hash_insert (&spt->pages, &page->hash_elem) == NULL;
}


void
spt_remove_page (struct supplemental_page_table *spt, struct page *page) {
	/* SPT가 정상 상태이고 page가 존재하면,
	   hash table에서 해당 page 항목을 먼저 제거한다. */
	if (spt != NULL && spt->initialized && page != NULL)
		hash_delete (&spt->pages, &page->hash_elem);

	/* page 자체의 자원 해제는 vm_dealloc_page()가 담당한다. */
	vm_dealloc_page (page);
}

/* Get the struct frame, that will be evicted. */
static struct frame *
vm_get_victim (void) {
	struct frame *victim = NULL;
	 /* TODO: The policy for eviction is up to you. */

	return victim;
}

/* Evict one page and return the corresponding frame.
 * Return NULL on error.*/
static struct frame *
vm_evict_frame (void) {
	struct frame *victim UNUSED = vm_get_victim ();
	/* TODO: swap out the victim and return the evicted frame. */

	return NULL;
}

/* palloc() and get frame. If there is no available page, evict the page
 * and return it. This always return valid address. That is, if the user pool
 * memory is full, this function evicts the frame to get the available memory
 * space.*/
static struct frame *
vm_get_frame (void) {
	struct frame *frame;
	void *kva;

	/* user page용 frame은 반드시 user pool에서 가져온다. */
	kva = palloc_get_page (PAL_USER);
	if (kva == NULL)
		PANIC ("todo");

	/* frame은 실제 물리 page 하나를 설명하는 메타데이터다. */
	frame = malloc (sizeof *frame);
	if (frame == NULL) {
		palloc_free_page (kva);
		PANIC ("todo");
	}

	frame->kva = kva;
	frame->page = NULL;

	ASSERT (frame != NULL);
	ASSERT (frame->page == NULL);
	return frame;
}

/* Growing the stack. */
static void
vm_stack_growth (void *addr UNUSED) {
}

/* Handle the fault on write_protected page */
static bool
vm_handle_wp (struct page *page UNUSED) {
}

/* Return true on success */
bool
vm_try_handle_fault (struct intr_frame *f UNUSED, void *addr,
		bool user UNUSED, bool write, bool not_present) {
	struct supplemental_page_table *spt = &thread_current ()->spt;
	struct page *page;

	/* 이번 단계에서는 not-present page fault만 처리한다.
	   write-protected page fault는 COW 단계에서 다룬다. */
	if (addr == NULL || !is_user_vaddr (addr) || !not_present)
		return false;

	/* fault가 난 주소가 SPT에 등록된 정상 page인지 확인한다. */
	page = spt_find_page (spt, addr);
	if (page == NULL)
		return false;

	/* read-only page에 write하려는 경우는 잘못된 접근이다. */
	if (write && !page->canwrite)
		return false;

	/* SPT에 있는 page라면 실제 frame을 붙여 fault를 해결한다. */
	return vm_do_claim_page (page);
}


/* Free the page.
 * DO NOT MODIFY THIS FUNCTION. */
void
vm_dealloc_page (struct page *page) {
	destroy (page);
	free (page);
}

/* Claim the page that allocate on VA. */
bool
vm_claim_page (void *va) {
	struct supplemental_page_table *spt = &thread_current ()->spt;
	struct page *page;

	/* SPT에서 이 va에 해당하는 page 설명서를 찾는다. */
	page = spt_find_page (spt, pg_round_down (va));
	if (page == NULL)
		return false;

	/* 찾은 page에 실제 frame을 붙인다. */
	return vm_do_claim_page (page);
}

/* Claim the PAGE and set up the mmu. */
static bool
vm_do_claim_page (struct page *page) {
	struct frame *frame = vm_get_frame ();
	struct thread *curr = thread_current ();

	/* page와 frame을 서로 연결한다. */
	frame->page = page;
	page->frame = frame;

	/* CPU가 page->va 접근 시 frame->kva를 찾을 수 있도록 pml4에 등록한다. */
	if (!pml4_set_page (curr->pml4, page->va, frame->kva, page->canwrite)) {
		frame->page = NULL;
		page->frame = NULL;
		palloc_free_page (frame->kva);
		free (frame);
		return false;
	}

	/* page 타입에 맞게 실제 내용을 frame에 채운다.
	   VM_UNINIT이면 uninit_initialize()가 호출된다. */
	if (!swap_in (page, frame->kva)) {
		pml4_clear_page (curr->pml4, page->va);
		frame->page = NULL;
		page->frame = NULL;
		palloc_free_page (frame->kva);
		free (frame);
		return false;
	}

	return true;
}


/* Initialize new supplemental page table */
void
supplemental_page_table_init (struct supplemental_page_table *spt) {
		/* SPT 내부 hash table을 초기화한다.
	   page_hash는 page->va로 hash 값을 만들고,
	   page_less는 page->va로 두 page를 비교한다. */
	hash_init (&spt->pages, page_hash, page_less, NULL);

	/* 이후 spt_find_page(), spt_insert_page()가 사용할 수 있게 표시한다. */
	spt->initialized = true;

}

/* Copy supplemental page table from src to dst */
bool
supplemental_page_table_copy (struct supplemental_page_table *dst UNUSED,
		struct supplemental_page_table *src UNUSED) {
}

/* Free the resource hold by the supplemental page table */
void
supplemental_page_table_kill (struct supplemental_page_table *spt UNUSED) {
	/* TODO: Destroy all the supplemental_page_table hold by thread and
	 * TODO: writeback all the modified contents to the storage. */
}

/* hash table이 struct page를 어느 bucket에 넣을지 결정하는 함수다. */
static uint64_t
page_hash (const struct hash_elem *e, void *aux UNUSED) {
	/* hash_elem만으로는 page->va를 볼 수 없으므로 struct page로 되돌린다. */
	const struct page *page = hash_entry (e, struct page, hash_elem);

	/* 이 구현에서 SPT의 key는 page->va다. */
	return hash_bytes (&page->va, sizeof page->va);
}

/* hash table 안에서 두 page의 순서를 비교하는 함수다. */
static bool
page_less (const struct hash_elem *a, const struct hash_elem *b,
		void *aux UNUSED) {
	/* 두 hash_elem을 각각 struct page로 되돌린다. */
	const struct page *pa = hash_entry (a, struct page, hash_elem);
	const struct page *pb = hash_entry (b, struct page, hash_elem);

	/* virtual address가 작은 page가 앞에 오게 한다. */
	return pa->va < pb->va;
}
