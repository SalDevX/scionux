/* The Colab panel's model: what sxn-colab draws, filled by a backend
 * (models.c from what sxn-models writes, demo.c invented). */
#include <time.h>

/* Colab's GPUs smallest first, by memory, as sxn-models compares them: G4
 * is an RTX PRO 6000 Blackwell, 96 GB */
enum { GPU_T4, GPU_L4, GPU_A100, GPU_H100, GPU_G4, NGPUS };
#define MAXMODELS 16

typedef struct {
	char name[48], title[64], about[96];
	double gib;                  /* the file's size */
	int need;                    /* the smallest GPU it fits on, GPU_* */
	int here;                    /* one of this machine's models */
} Cmodel;

enum { ACCOUNT_CHECKING, ACCOUNT_OK, ACCOUNT_SIGNIN, ACCOUNT_NOANSWER };

typedef struct {
	int cli;                     /* the Colab CLI is installed */
	int account;                 /* ACCOUNT_* */
	double balance;              /* compute units left */
	int offered[NGPUS];          /* on the plan: 1, 0, or -1 unknown */
	double rates[NGPUS];         /* units an hour, learned while each ran; 0 unknown */
	Cmodel models[MAXMODELS];
	int nmodels;
	char speech[64];             /* Whisper's title, and its size */
	double speechgib;

	/* the choice (sxn-models' remote-* settings) */
	char text[48];               /* a model's name, or "none" for Whisper alone */
	int gpu;                     /* the GPU chosen, GPU_*; -1 the one the model needs */
	int whisper;                 /* Whisper beside it */
	int idle;                    /* minutes unused before it's released; 0 never */

	/* the machine (the runtime folder's colab, colab-machine, colab-used) */
	char model[48], phase[16], detail[256];
	int mgpu;                    /* its GPU, -1 none or another */
	int mwhisper;                /* Whisper on it */
	time_t since, used;          /* made, last used; 0 unknown */
	double rate;                 /* units an hour; 0 unknown */
} Colab;

typedef struct {
	int (*start)(void);          /* 0 if it can't */
	void (*refresh)(void);       /* ask for the balance again */
	void (*save)(void);          /* write the choice */
	void (*run)(void);           /* a machine with the choice, or the one running set up again */
	void (*stop)(void);          /* release it */
	void (*signin)(void);        /* sign in, in a terminal */
} Backend;

extern Colab co;
extern const Backend models, demo;

/* the backends call this when anything in co has changed */
void colabchanged(void);

/* shared by the backends (models.c): the catalogs beside this folder */
void readcatalogs(const char *root);
int gpuindex(const char *name);
extern const char *gpunames[NGPUS];
const char *article(int gpu);
