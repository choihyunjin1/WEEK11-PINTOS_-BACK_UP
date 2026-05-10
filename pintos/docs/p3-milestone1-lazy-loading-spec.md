# Pintos Project 3 Milestone 1 Spec

## Goal

Milestone 1의 목표는 `tests/userprog/args-none`를 Project 3 구조 안에서 통과시키는 것이다.

단기 통과만을 위해 Project 2 방식으로 되돌리지 않는다. 반드시 아래 흐름을 만든다.

```text
ELF segment를 SPT에 예약
첫 stack page를 SPT에 등록하고 즉시 claim
page fault 발생
SPT에서 page 조회
frame 할당
pml4 매핑
lazy_load_segment()로 실제 파일 내용 로드
```

## Non-Goals

- swap out 구현은 하지 않는다.
- stack growth는 하지 않는다.
- mmap은 하지 않는다.
- fork copy는 하지 않는다.
- COW는 하지 않는다.
- 전체 VM 테스트 통과를 목표로 하지 않는다.

## Target Test

```bash
cd /workspaces/pintos_22.04_lab_docker/pintos/vm
make
cd build
export PATH="/workspaces/pintos_22.04_lab_docker/pintos/utils:$PATH"
make tests/userprog/args-none.result
cat tests/userprog/args-none.result
```

Expected:

```text
PASS
```

## Required Blocks

### 1. SPT Metadata

Files:

- `/workspaces/pintos_22.04_lab_docker/pintos/include/vm/vm.h`
- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

Required data:

```c
struct page {
    bool canwrite;
    struct thread *owner;
    struct hash_elem hash_elem;
};

struct supplemental_page_table {
    struct hash pages;
    bool initialized;
};
```

Required functions:

```c
void supplemental_page_table_init (struct supplemental_page_table *spt);
struct page *spt_find_page (struct supplemental_page_table *spt, void *va);
bool spt_insert_page (struct supplemental_page_table *spt, struct page *page);
void spt_remove_page (struct supplemental_page_table *spt, struct page *page);
```

Purpose:

```text
SPT는 "이 user virtual page가 합법적인 주소인가?"를 판단하는 예약표다.
pml4는 실제 RAM frame이 붙은 뒤에만 알 수 있으므로, lazy loading에는 SPT가 필요하다.
```

### 2. Uninit Page Reservation

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

Required function:

```c
bool vm_alloc_page_with_initializer (
    enum vm_type type,
    void *upage,
    bool writable,
    vm_initializer *init,
    void *aux
);
```

Purpose:

```text
frame을 할당하지 않는다.
pml4에도 매핑하지 않는다.
struct page만 만들고 SPT에 넣는다.
실제 내용 로드는 첫 page fault까지 미룬다.
```

Important distinction:

```c
vm_initializer *init;
bool (*page_initializer) (struct page *, enum vm_type, void *);
```

`init` is the content loader, for example `lazy_load_segment(page, aux)`.

`page_initializer` is the type converter, for example `anon_initializer(page, type, kva)`.

### 3. Anonymous Page Initializer

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/anon.c`

Required function:

```c
bool anon_initializer (struct page *page, enum vm_type type, void *kva);
```

Purpose:

```text
VM_UNINIT page가 첫 fault 때 VM_ANON page처럼 동작하도록 operations를 바꾼다.
```

Minimum behavior:

```c
page->operations = &anon_ops;
return true;
```

### 4. Frame Claim

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

Required functions:

```c
static struct frame *vm_get_frame (void);
bool vm_claim_page (void *va);
static bool vm_do_claim_page (struct page *page);
```

Purpose:

```text
SPT에 예약된 page에 실제 RAM frame을 붙인다.
pml4_set_page()로 user virtual address -> frame mapping을 만든다.
swap_in()을 호출해 page 내용을 채운다.
```

Minimum behavior:

```text
vm_get_frame()
  palloc_get_page(PAL_USER)
  malloc(sizeof struct frame)

vm_claim_page(va)
  spt_find_page()
  vm_do_claim_page()

vm_do_claim_page(page)
  vm_get_frame()
  frame <-> page 연결
  pml4_set_page()
  swap_in()
```

### 5. Initial Stack

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/userprog/process.c`

Required function:

```c
static bool setup_stack (struct intr_frame *if_);
```

Purpose:

```text
첫 stack page는 lazy loading하지 않는다.
process load 시점에 SPT에 등록하고 즉시 frame을 claim한다.
```

Minimum behavior:

```text
stack_bottom = USER_STACK - PGSIZE
vm_alloc_page(VM_ANON | VM_MARKER_0, stack_bottom, true)
vm_claim_page(stack_bottom)
if_->rsp = USER_STACK
```

### 6. Executable Lazy Loading

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/userprog/process.c`

Required structure:

```c
struct lazy_load_arg {
    struct file *file;
    off_t ofs;
    size_t read_bytes;
    size_t zero_bytes;
};
```

Required functions:

```c
static bool lazy_load_segment (struct page *page, void *aux);
static bool load_segment (
    struct file *file,
    off_t ofs,
    uint8_t *upage,
    uint32_t read_bytes,
    uint32_t zero_bytes,
    bool writable
);
```

Purpose:

```text
load_segment()는 파일을 바로 RAM에 읽지 않는다.
각 page마다 lazy_load_arg를 만들고 SPT에 예약한다.
lazy_load_segment()는 page fault 때 실제 파일 내용을 frame에 읽는다.
```

Minimum behavior:

```text
load_segment()
  page_read_bytes / page_zero_bytes 계산
  lazy_load_arg 생성
  vm_alloc_page_with_initializer(VM_ANON, upage, writable, lazy_load_segment, aux)
  ofs/read_bytes/zero_bytes/upage 갱신

lazy_load_segment()
  page->frame->kva 확인
  file_read_at(file, kva, read_bytes, ofs)
  memset(kva + read_bytes, 0, zero_bytes)
  free(aux)
```

### 7. Page Fault Handler

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

Required function:

```c
bool vm_try_handle_fault (
    struct intr_frame *f,
    void *addr,
    bool user,
    bool write,
    bool not_present
);
```

Purpose:

```text
page fault 주소가 SPT에 예약된 정상 page인지 확인한다.
정상 page라면 frame을 claim해서 fault를 해결한다.
```

Minimum behavior:

```text
addr == NULL -> false
kernel address -> false
not_present == false -> false
spt_find_page(spt, addr) == NULL -> false
write && !page->canwrite -> false
else vm_do_claim_page(page)
```

## Flowchart

```mermaid
flowchart TD
    A["process_exec()"] --> B["load()"]
    B --> C["load_segment()"]
    C --> D["vm_alloc_page_with_initializer()"]
    D --> E["SPT에 VM_UNINIT page 등록"]
    B --> F["setup_stack()"]
    F --> G["stack page SPT 등록"]
    G --> H["vm_claim_page(stack_bottom)"]
    H --> I["vm_do_claim_page()"]
    I --> J["pml4_set_page()"]
    J --> K["swap_in()"]
    K --> L["uninit_initialize()"]
    L --> M["anon_initializer()"]
    M --> N["stack frame 준비 완료"]
    B --> O["user mode 시작"]
    O --> P["code page 접근"]
    P --> Q["page fault"]
    Q --> R["vm_try_handle_fault()"]
    R --> S["spt_find_page()"]
    S --> T["vm_do_claim_page()"]
    T --> U["swap_in()"]
    U --> V["uninit_initialize()"]
    V --> W["anon_initializer()"]
    W --> X["lazy_load_segment()"]
    X --> Y["file_read_at() + memset()"]
    Y --> Z["instruction 재시도"]
```

## Implementation Order

Use this order when rewriting without AI:

```text
1. include/vm/vm.h
   page metadata, SPT metadata 추가

2. vm/vm.c
   page_hash(), page_less()
   supplemental_page_table_init()
   spt_find_page()
   spt_insert_page()
   spt_remove_page()

3. vm/vm.c
   vm_alloc_page_with_initializer()

4. vm/anon.c
   anon_initializer()

5. vm/vm.c
   vm_get_frame()
   vm_claim_page()
   vm_do_claim_page()

6. userprog/process.c
   setup_stack()

7. userprog/process.c
   struct lazy_load_arg
   lazy_load_segment()
   load_segment()

8. vm/vm.c
   vm_try_handle_fault()

9. test
   make
   make tests/userprog/args-none.result
```

## Debug Milestones

Expected progress:

```text
After steps 1-4:
  make passes.
  args-none still fails at initd load or later.

After step 5:
  make passes.
  frame claim path exists.
  args-none still fails because loader/fault path is incomplete.

After step 6:
  setup_stack no longer blocks load.
  failure moves to code page fault handling.

After steps 7-8:
  args-none should pass.
```

## Common Mistakes

```text
1. vm_alloc_page_with_initializer()에서 frame을 할당하는 것
   -> wrong. This function only reserves a page in SPT.

2. palloc_get_page()에 PAL_USER를 빼먹는 것
   -> user frame은 user pool에서 와야 한다.

3. page_initializer 타입을 vm_initializer로 선언하는 것
   -> lazy content loader와 page type initializer는 타입이 다르다.

4. load_segment()에서 aux를 재사용하는 것
   -> page마다 별도 lazy_load_arg가 필요하다.

5. lazy_load_segment()에서 aux를 free하지 않는 것
   -> fault 후 더 이상 필요 없으므로 해제한다.

6. vm_try_handle_fault()에서 SPT 조회 없이 vm_do_claim_page(NULL)를 호출하는 것
   -> 반복 page fault나 kernel panic으로 이어진다.
```

## Appendix A: Before/After Code Blocks

이 부록은 기준 상태에서 Milestone 1을 다시 작성할 때 보는 실전 블록이다.

라인 번호는 기준 template 상태 기준의 대략적인 위치다. 실제 편집 시에는 함수명으로 찾는 것이 더 안전하다.

### A-1. SPT Metadata

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/include/vm/vm.h`

#### A-1-1. include 추가

수정 전:

```c
#include <stdbool.h>
#include "threads/palloc.h"
```

수정 후:

```c
#include <stdbool.h>
#include "hash.h"
#include "threads/palloc.h"
```

이 블록은 `struct hash`, `struct hash_elem`을 쓰기 위한 준비다.

수도코드:

```text
hash table 타입을 쓰려면 hash.h를 include한다.
struct page 안에 hash_elem을 넣을 수 있게 준비한다.
```


#### A-1-2. struct page 확장

수정 전:

```c
struct page {
	const struct page_operations *operations;
	void *va;              /* Address in terms of user space */
	struct frame *frame;   /* Back reference for frame */

	/* Your implementation */

	/* Per-type data are binded into the union.
	 * Each function automatically detects the current union */
	union {
		struct uninit_page uninit;
		struct anon_page anon;
		struct file_page file;
#ifdef EFILESYS
		struct page_cache page_cache;
#endif
	};
};
```

수정 후:

```c
struct page {
	const struct page_operations *operations;
	void *va;              /* Address in terms of user space */
	struct frame *frame;   /* Back reference for frame */

	/* Your implementation */

	bool canwrite;
	struct thread *owner;
	struct hash_elem hash_elem;

	/* Per-type data are binded into the union.
	 * Each function automatically detects the current union */
	union {
		struct uninit_page uninit;
		struct anon_page anon;
		struct file_page file;
#ifdef EFILESYS
		struct page_cache page_cache;
#endif
	};
};
```

이 블록은 page마다 `writable` 여부, 소유 thread, SPT hash 연결고리를 저장한다.

수도코드:

```text
page마다 쓰기 가능 여부를 저장한다.
page마다 소유 thread를 저장한다.
page마다 SPT hash table에 들어갈 연결 노드를 저장한다.
```


#### A-1-3. struct supplemental_page_table 구현

수정 전:

```c
struct supplemental_page_table {
};
```

수정 후:

```c
struct supplemental_page_table {
	struct hash pages;
	bool initialized;
};
```

이 블록은 process별 SPT를 hash table로 만든다.

수도코드:

```text
process마다 hash table 하나를 가진다.
hash table 초기화 여부를 bool 값으로 기억한다.
```


### A-2. SPT Helper Declarations

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

수정 전:

```c
/* Helpers */
static struct frame *vm_get_victim (void);
static bool vm_do_claim_page (struct page *page);
static struct frame *vm_evict_frame (void);
```

수정 후:

```c
/* Helpers */
static struct frame *vm_get_victim (void);
static bool vm_do_claim_page (struct page *page);
static struct frame *vm_evict_frame (void);

static uint64_t page_hash (const struct hash_elem *e, void *aux UNUSED);
static bool page_less (const struct hash_elem *a,
		const struct hash_elem *b, void *aux UNUSED);
```

이 블록은 SPT hash table이 page를 `page->va` 기준으로 저장/검색하게 만드는 helper 선언이다.

수도코드:

```text
page_hash 함수 원형을 선언한다.
page_less 함수 원형을 선언한다.
SPT hash table은 page->va를 기준으로 동작하게 한다.
```


### A-3. vm_alloc_page_with_initializer()

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

수정 전:

```c
bool
vm_alloc_page_with_initializer (enum vm_type type, void *upage, bool writable,
		vm_initializer *init, void *aux) {

	ASSERT (VM_TYPE(type) != VM_UNINIT)

	struct supplemental_page_table *spt = &thread_current ()->spt;

	/* Check wheter the upage is already occupied or not. */
	if (spt_find_page (spt, upage) == NULL) {
		/* TODO: Create the page, fetch the initialier according to the VM type,
		 * TODO: and then create "uninit" page struct by calling uninit_new. You
		 * TODO: should modify the field after calling the uninit_new. */

		/* TODO: Insert the page into the spt. */
	}
err:
	return false;
}
```

수정 후:

```c
bool
vm_alloc_page_with_initializer (enum vm_type type, void *upage, bool writable,
		vm_initializer *init, void *aux) {

	ASSERT (VM_TYPE(type) != VM_UNINIT)

	struct supplemental_page_table *spt = &thread_current ()->spt;
	bool (*page_initializer) (struct page *, enum vm_type, void *) = NULL;
	struct page *page;

	upage = pg_round_down (upage);

	if (spt_find_page (spt, upage) == NULL) {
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

		page = malloc (sizeof *page);
		if (page == NULL)
			goto err;

		uninit_new (page, upage, init, type, aux, page_initializer);
		page->canwrite = writable;
		page->owner = thread_current ();

		if (spt_insert_page (spt, page))
			return true;

		free (page);
	}
err:
	return false;
}
```

이 블록은 frame을 만들지 않는다. SPT에 "나중에 claim할 page"만 예약한다.

수도코드:

```text
upage를 page 시작 주소로 내린다.
SPT에 같은 주소가 이미 있으면 실패한다.
최종 타입이 VM_ANON이면 anon_initializer를 고른다.
최종 타입이 VM_FILE이면 file_backed_initializer를 고른다.
struct page를 malloc한다.
uninit_new로 VM_UNINIT page를 만든다.
쓰기 가능 여부와 owner를 채운다.
SPT에 page를 삽입한다.
삽입 실패 시 page를 free한다.
```


### A-4. SPT Find/Insert/Remove

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

#### A-4-1. spt_find_page()

수정 전:

```c
struct page *
spt_find_page (struct supplemental_page_table *spt UNUSED, void *va UNUSED) {
	struct page *page = NULL;
	/* TODO: Fill this function. */

	return page;
}
```

수정 후:

```c
struct page *
spt_find_page (struct supplemental_page_table *spt, void *va) {
	struct page key;
	struct hash_elem *e;

	if (spt == NULL || !spt->initialized || va == NULL)
		return NULL;

	key.va = pg_round_down (va);
	e = hash_find (&spt->pages, &key.hash_elem);

	return e != NULL ? hash_entry (e, struct page, hash_elem) : NULL;
}
```

이 블록은 fault 주소나 요청 주소를 page 시작 주소로 내린 뒤 SPT에서 찾는다.

수도코드:

```text
spt, va가 유효한지 확인한다.
va를 page 시작 주소로 내린다.
검색용 임시 page의 va에 저장한다.
hash_find로 같은 va의 page를 찾는다.
찾으면 struct page 포인터로 변환해 반환한다.
없으면 NULL을 반환한다.
```


#### A-4-2. spt_insert_page()

수정 전:

```c
bool
spt_insert_page (struct supplemental_page_table *spt UNUSED,
		struct page *page UNUSED) {
	int succ = false;
	/* TODO: Fill this function. */

	return succ;
}
```

수정 후:

```c
bool
spt_insert_page (struct supplemental_page_table *spt, struct page *page) {
	if (spt == NULL || page == NULL || !spt->initialized)
		return false;

	return hash_insert (&spt->pages, &page->hash_elem) == NULL;
}
```

이 블록은 같은 `va`가 이미 있으면 중복 삽입을 실패시킨다.

수도코드:

```text
spt와 page가 유효한지 확인한다.
SPT가 초기화되었는지 확인한다.
hash_insert로 page를 넣는다.
기존 원소가 없었으면 성공을 반환한다.
중복 원소가 있으면 실패를 반환한다.
```


#### A-4-3. spt_remove_page()

수정 전:

```c
void
spt_remove_page (struct supplemental_page_table *spt, struct page *page) {
	vm_dealloc_page (page);
	return true;
}
```

수정 후:

```c
void
spt_remove_page (struct supplemental_page_table *spt, struct page *page) {
	if (spt != NULL && spt->initialized && page != NULL)
		hash_delete (&spt->pages, &page->hash_elem);

	vm_dealloc_page (page);
}
```

이 블록은 SPT hash에서 page를 제거한 뒤 page 자원을 해제한다.

수도코드:

```text
spt와 page가 유효하면 hash table에서 page를 제거한다.
vm_dealloc_page로 page 타입별 destroy를 호출한다.
struct page 메모리를 해제한다.
```


### A-5. Frame Claim Path

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

#### A-5-1. include 추가

수정 전:

```c
#include "threads/malloc.h"
#include "vm/vm.h"
```

수정 후:

```c
#include "threads/malloc.h"
#include "threads/vaddr.h"
#include "threads/mmu.h"
#include "vm/vm.h"
```

이 블록은 `pg_round_down()`, `pml4_set_page()`, `pml4_clear_page()`를 쓰기 위한 준비다.

수도코드:

```text
주소를 page 단위로 내리기 위해 vaddr.h를 include한다.
pml4 mapping 함수를 쓰기 위해 mmu.h를 include한다.
```


#### A-5-2. vm_get_frame()

수정 전:

```c
static struct frame *
vm_get_frame (void) {
	struct frame *frame = NULL;
	/* TODO: Fill this function. */

	ASSERT (frame != NULL);
	ASSERT (frame->page == NULL);
	return frame;
}
```

수정 후:

```c
static struct frame *
vm_get_frame (void) {
	struct frame *frame;
	void *kva;

	kva = palloc_get_page (PAL_USER);
	if (kva == NULL)
		PANIC ("todo");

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
```

이 블록은 user pool에서 실제 frame을 가져오고 `struct frame` 메타데이터를 만든다.

수도코드:

```text
PAL_USER로 물리 page 하나를 가져온다.
가져오지 못하면 아직은 PANIC 처리한다.
struct frame을 malloc한다.
frame->kva에 물리 page의 kernel virtual address를 저장한다.
frame->page는 아직 비워둔다.
frame을 반환한다.
```


#### A-5-3. vm_claim_page()

수정 전:

```c
bool
vm_claim_page (void *va UNUSED) {
	struct page *page = NULL;
	/* TODO: Fill this function */

	return vm_do_claim_page (page);
}
```

수정 후:

```c
bool
vm_claim_page (void *va) {
	struct supplemental_page_table *spt = &thread_current ()->spt;
	struct page *page;

	page = spt_find_page (spt, pg_round_down (va));
	if (page == NULL)
		return false;

	return vm_do_claim_page (page);
}
```

이 블록은 `va`에 해당하는 page를 SPT에서 찾아 실제 claim 함수로 넘긴다.

수도코드:

```text
현재 thread의 SPT를 가져온다.
va를 page 시작 주소로 내린다.
SPT에서 해당 page를 찾는다.
없으면 실패한다.
있으면 vm_do_claim_page에 넘긴다.
```


#### A-5-4. vm_do_claim_page()

수정 전:

```c
static bool
vm_do_claim_page (struct page *page) {
	struct frame *frame = vm_get_frame ();

	/* Set links */
	frame->page = page;
	page->frame = frame;

	/* TODO: Insert page table entry to map page's VA to frame's PA. */

	return swap_in (page, frame->kva);
}
```

수정 후:

```c
static bool
vm_do_claim_page (struct page *page) {
	struct frame *frame = vm_get_frame ();
	struct thread *curr = thread_current ();

	frame->page = page;
	page->frame = frame;

	if (!pml4_set_page (curr->pml4, page->va, frame->kva, page->canwrite)) {
		frame->page = NULL;
		page->frame = NULL;
		palloc_free_page (frame->kva);
		free (frame);
		return false;
	}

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
```

이 블록은 SPT page에 실제 frame을 붙이고 pml4 매핑을 만든다.

수도코드:

```text
새 frame을 가져온다.
page와 frame을 서로 연결한다.
pml4에 page->va 와 frame->kva를 매핑한다.
매핑 실패 시 frame과 연결을 정리하고 실패한다.
swap_in으로 page 내용을 frame에 채운다.
swap_in 실패 시 pml4 매핑과 frame을 정리하고 실패한다.
성공하면 true를 반환한다.
```


### A-6. supplemental_page_table_init() And Hash Functions

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

#### A-6-1. supplemental_page_table_init()

수정 전:

```c
void
supplemental_page_table_init (struct supplemental_page_table *spt UNUSED) {
}
```

수정 후:

```c
void
supplemental_page_table_init (struct supplemental_page_table *spt) {
	hash_init (&spt->pages, page_hash, page_less, NULL);
	spt->initialized = true;
}
```

이 블록은 새 process의 SPT hash table을 초기화한다.

수도코드:

```text
hash_init으로 spt->pages를 초기화한다.
hash 함수는 page_hash를 사용한다.
비교 함수는 page_less를 사용한다.
initialized를 true로 바꾼다.
```


#### A-6-2. page_hash(), page_less()

수정 전:

```c
/* No helper functions */
```

수정 후:

```c
static uint64_t
page_hash (const struct hash_elem *e, void *aux UNUSED) {
	const struct page *page = hash_entry (e, struct page, hash_elem);

	return hash_bytes (&page->va, sizeof page->va);
}

static bool
page_less (const struct hash_elem *a, const struct hash_elem *b,
		void *aux UNUSED) {
	const struct page *pa = hash_entry (a, struct page, hash_elem);
	const struct page *pb = hash_entry (b, struct page, hash_elem);

	return pa->va < pb->va;
}
```

이 블록은 hash table의 key를 `page->va`로 정한다.

수도코드:

```text
hash_elem을 struct page로 되돌린다.
page->va bytes를 hash 값으로 만든다.
두 page를 비교할 때 page->va가 작은 쪽을 앞에 둔다.
```


### A-7. Anonymous Initializer

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/anon.c`

수정 전:

```c
bool
anon_initializer (struct page *page, enum vm_type type, void *kva) {
	/* Set up the handler */
	page->operations = &anon_ops;

	struct anon_page *anon_page = &page->anon;
}
```

수정 후:

```c
bool
anon_initializer (struct page *page, enum vm_type type, void *kva) {
	page->operations = &anon_ops;

	return true;
}
```

이 블록은 `VM_UNINIT` page가 첫 fault 때 `VM_ANON` page처럼 동작하도록 operation table을 바꾼다.

수도코드:

```text
page의 operation table을 anon_ops로 바꾼다.
추가로 초기화할 anon 전용 데이터는 아직 없다.
성공을 반환한다.
```


### A-8. setup_stack()

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/userprog/process.c`

수정 전:

```c
static bool
setup_stack (struct intr_frame *if_) {
	bool success = false;
	void *stack_bottom = (void *) (((uint8_t *) USER_STACK) - PGSIZE);

	/* TODO: Map the stack on stack_bottom and claim the page immediately.
	 * TODO: If success, set the rsp accordingly.
	 * TODO: You should mark the page is stack. */
	/* TODO: Your code goes here */

	return success;
}
```

수정 후:

```c
static bool
setup_stack (struct intr_frame *if_) {
	bool success = false;
	void *stack_bottom = (void *) (((uint8_t *) USER_STACK) - PGSIZE);

	if (vm_alloc_page (VM_ANON | VM_MARKER_0, stack_bottom, true)) {
		success = vm_claim_page (stack_bottom);
		if (success)
			if_->rsp = USER_STACK;
	}

	return success;
}
```

이 블록은 첫 stack page를 SPT에 등록하고 즉시 frame을 claim한다.

수도코드:

```text
stack_bottom을 USER_STACK - PGSIZE로 계산한다.
stack_bottom을 VM_ANON stack page로 SPT에 등록한다.
등록 성공 시 vm_claim_page로 즉시 frame을 붙인다.
claim 성공 시 rsp를 USER_STACK으로 설정한다.
성공 여부를 반환한다.
```


### A-9. Executable Lazy Loading

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/userprog/process.c`

#### A-9-1. lazy_load_arg + lazy_load_segment()

수정 전:

```c
static bool
lazy_load_segment (struct page *page, void *aux) {
	/* TODO: Load the segment from the file */
	/* TODO: This called when the first page fault occurs on address VA. */
	/* TODO: VA is available when calling this function. */
}
```

수정 후:

```c
struct lazy_load_arg {
	struct file *file;
	off_t ofs;
	size_t read_bytes;
	size_t zero_bytes;
};

static bool
lazy_load_segment (struct page *page, void *aux) {
	struct lazy_load_arg *args = aux;
	void *kva = page->frame->kva;
	bool success = false;

	lock_acquire (&filesys_lock);
	if (file_read_at (args->file, kva, args->read_bytes, args->ofs)
			== (off_t) args->read_bytes) {
		memset ((uint8_t *) kva + args->read_bytes, 0, args->zero_bytes);
		success = true;
	}
	lock_release (&filesys_lock);

	free (args);
	return success;
}
```

이 블록은 page fault 시 실행 파일에서 해당 page 내용을 frame으로 읽는다.

수도코드:

```text
aux를 lazy_load_arg로 해석한다.
page에 연결된 frame의 kva를 가져온다.
file_read_at으로 파일 내용을 kva에 읽는다.
읽은 뒤 남은 영역은 0으로 채운다.
aux를 free한다.
성공 여부를 반환한다.
```


#### A-9-2. load_segment() loop 내부

수정 전:

```c
/* TODO: Set up aux to pass information to the lazy_load_segment. */
void *aux = NULL;
if (!vm_alloc_page_with_initializer (VM_ANON, upage,
                                     writable, lazy_load_segment, aux))
	return false;

/* Advance. */
read_bytes -= page_read_bytes;
zero_bytes -= page_zero_bytes;
upage += PGSIZE;
```

수정 후:

```c
struct lazy_load_arg *aux = malloc (sizeof *aux);
if (aux == NULL)
	return false;

aux->file = file;
aux->ofs = ofs;
aux->read_bytes = page_read_bytes;
aux->zero_bytes = page_zero_bytes;

if (!vm_alloc_page_with_initializer (VM_ANON, upage,
                                     writable, lazy_load_segment, aux)) {
	free (aux);
	return false;
}

/* Advance. */
read_bytes -= page_read_bytes;
zero_bytes -= page_zero_bytes;
ofs += page_read_bytes;
upage += PGSIZE;
```

이 블록은 각 executable page가 나중에 어디서 무엇을 읽어야 하는지 `aux`로 저장한다.

수도코드:

```text
page마다 lazy_load_arg를 malloc한다.
file, ofs, read_bytes, zero_bytes를 저장한다.
vm_alloc_page_with_initializer로 SPT에 예약한다.
예약 실패 시 aux를 free하고 실패한다.
read_bytes, zero_bytes, ofs, upage를 다음 page로 이동한다.
```


### A-10. vm_try_handle_fault()

File:

- `/workspaces/pintos_22.04_lab_docker/pintos/vm/vm.c`

수정 전:

```c
bool
vm_try_handle_fault (struct intr_frame *f UNUSED, void *addr UNUSED,
		bool user UNUSED, bool write UNUSED, bool not_present UNUSED) {
	struct supplemental_page_table *spt UNUSED = &thread_current ()->spt;
	struct page *page = NULL;
	/* TODO: Validate the fault */
	/* TODO: Your code goes here */

	return vm_do_claim_page (page);
}
```

수정 후:

```c
bool
vm_try_handle_fault (struct intr_frame *f UNUSED, void *addr,
		bool user UNUSED, bool write, bool not_present) {
	struct supplemental_page_table *spt = &thread_current ()->spt;
	struct page *page;

	if (addr == NULL || !is_user_vaddr (addr) || !not_present)
		return false;

	page = spt_find_page (spt, addr);
	if (page == NULL)
		return false;

	if (write && !page->canwrite)
		return false;

	return vm_do_claim_page (page);
}
```

이 블록은 page fault 주소가 SPT에 예약된 정상 page면 frame을 붙여 fault를 해결한다.

수도코드:

```text
fault 주소가 NULL이면 실패한다.
fault 주소가 user address가 아니면 실패한다.
not-present fault가 아니면 실패한다.
SPT에서 fault 주소의 page를 찾는다.
없으면 실패한다.
write fault인데 page가 writable이 아니면 실패한다.
정상 page면 vm_do_claim_page로 frame을 붙인다.
```

