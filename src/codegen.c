#include <stdint.h>
#include <assert.h>
#include "transform.c"

typedef struct {
	char *id;
	uint16_t addr;
} Proc;

typedef struct {
	Proc *items;
	size_t count;
	size_t capacity;
} ProcCont;

typedef struct {
	char *id;
	uint16_t addr;
	size_t len;
} Data;

typedef struct {
	Data *items;
	size_t count;
	size_t capacity;
} DataCont;

typedef struct {
	uint8_t *items;
	size_t count;
	size_t capacity;
} Bytes;

typedef struct {
	ProcCont proc;
	DataCont data;
	uint16_t addr;
	Bytes bytes;
	Proc *cur_proc;
	bool failed;
} CodegenCtx;

static AST vf = {
	.kind = AST_OPR,
	.as.opr.kind = OPR_VREG,
	.as.opr.val = 0xF,
};

static AST ir = {
	.kind = AST_OPR,
	.as.opr.kind = OPR_IREG,
};

void codegen_error(CodegenCtx *ctx, Location loc, char *msg) {
	ctx->failed = true;
	throw_error(loc, msg);
}

void push_byte(CodegenCtx *ctx, uint8_t byte) {
	da_append(&ctx->bytes, byte);
}

Proc *get_proc(CodegenCtx *ctx, char *id) {
	for (size_t i = 0; i < ctx->proc.count; i++) {
		if (strcmp(ctx->proc.items[i].id, id) == 0) {
			return ctx->proc.items + i;
		}
	}
	return NULL;
}

Data *get_data(CodegenCtx *ctx, char *id) {
	for (size_t i = 0; i < ctx->data.count; i++) {
		if (strcmp(ctx->data.items[i].id, id) == 0) {
			return ctx->data.items + i;
		}
	}
	return NULL;
}

void emit_word(CodegenCtx *ctx, uint16_t word) {
	push_byte(ctx, (word >> 8) & 0xFF);
	push_byte(ctx, word & 0xFF);
	ctx->addr += 2;
}

size_t emit_jump_placeholder(CodegenCtx *ctx) {
	emit_word(ctx, 0);
	return ctx->bytes.count - 2;
}

void emit_jump(CodegenCtx *ctx, uint16_t addr) {
	emit_word(ctx, 0x1000 | (addr & 0xFFF));
}

void patch_jump_address(CodegenCtx *ctx, size_t place, uint16_t addr) {
	uint16_t inst = 0x1000 | (addr & 0xFFF);
	ctx->bytes.items[place] = (inst >> 8) & 0xFF;
	ctx->bytes.items[place + 1] = inst & 0xFF;
}

void emit_ld(CodegenCtx *ctx, AST *dst, AST *src);

void emit_arr(CodegenCtx *ctx, AST_Opr o, Location loc) {
	Data *dt = get_data(ctx, o.as.arr.ptr->as.id);
	if (!dt) {
		codegen_error(ctx, loc, "no such data");
		return;
	}

	AST_Opr oi = o.as.arr.idx->as.opr;
	uint16_t caddr = dt->addr;

	if (oi.kind == OPR_IMM) {
		caddr += (oi.val & 0xFF);
	}

	AST addr = {
		.kind = AST_OPR,
		.as.opr.kind = OPR_IMM,
		.as.opr.val = caddr,
	};

	emit_ld(ctx, &ir, &addr);

	if (oi.kind == OPR_VREG) {
		/* Fx1E - ADD I, Vx */
		if (oi.val == 0)
			codegen_error(ctx, loc, "v0 cannot be array index");
		emit_word(ctx, 0xF01E | ((oi.val & 0xF) << 8));
	} else if (oi.kind == OPR_IMM) {
		/* Do nothing */
	} else {
		codegen_error(ctx, loc, "unsupported operation");
	}
}

void emit_ld(CodegenCtx *ctx, AST *dst, AST *src) {
	AST_Opr od = dst->as.opr;
	AST_Opr os = src->as.opr;

	if (od.kind == OPR_VREG && os.kind == OPR_VREG) {
		/* 8xy0 - LD Vx, Vy */
		uint16_t inst = 0x8000;
		inst |= (od.val) << 8;
		inst |= (os.val) << 4;
		emit_word(ctx, inst);
	} else if (od.kind == OPR_VREG && os.kind == OPR_IMM) {
		/* 6xkk - LD Vx, byte */
		uint16_t inst = 0x6000;
		inst |= (od.val) << 8;
		inst |= (os.val & 0xFF);
		emit_word(ctx, inst);
	} else if (od.kind == OPR_IREG && os.kind == OPR_IMM) {
		emit_word(ctx, 0xA000 | (os.val & 0xFFF));
	} else if (od.kind == OPR_DT && os.kind == OPR_VREG) {
		/* Fx15 - LD DT, Vx */
		emit_word(ctx, 0xF015 | ((os.val & 0xF) << 8));
	} else if (od.kind == OPR_DT && os.kind == OPR_IMM) {
		emit_ld(ctx, &vf, src);
		emit_word(ctx, 0xFF15);
	} else if (od.kind == OPR_VREG && os.kind == OPR_DT) {
		/* Fx07 - LD Vx, DT */
		emit_word(ctx, 0xF007 | ((od.val & 0xF) << 8));
	} else if (od.kind == OPR_VREG && os.kind == OPR_DT) {
		emit_word(ctx, 0xF007 | ((od.val & 0xF) << 8));
	} else if (od.kind == OPR_MEM && os.kind == OPR_VREG) {
		/* Fx55 - LD [I], Vx */
		emit_word(ctx, 0xF055 | ((os.val & 0xF) << 8));
	} else if (od.kind == OPR_VREG && os.kind == OPR_MEM) {
		/* Fx65 - LD Vx, [I] */
		emit_word(ctx, 0xF065 | ((od.val & 0xF) << 8));
	} else if (od.kind == OPR_ARR && os.kind == OPR_VREG) {
		emit_arr(ctx, od, dst->loc);
		if (os.val != 0) emit_word(ctx, 0x8000 | ((os.val & 0xF) << 4));
		emit_word(ctx, 0xF055);
	} else if (od.kind == OPR_VREG && os.kind == OPR_ARR) {
		emit_arr(ctx, os, src->loc);
		emit_word(ctx, 0xF065);
		if (od.val != 0) emit_word(ctx, 0x8000 | ((od.val & 0xF) << 8));
	} else if (od.kind == OPR_ARR && os.kind == OPR_IMM) {
		emit_arr(ctx, od, dst->loc);
		emit_word(ctx, 0x6000 | (os.val & 0xFF));
		emit_word(ctx, 0xF055);
	} else if (od.kind == OPR_IREG && os.kind == OPR_CHAR) {
		/* Fx33 - LD B, Vx */
		AST_Opr reg = os.as.chr.reg->as.opr;
		Location reg_loc = os.as.chr.reg->loc;
		switch (reg.kind) {
		case OPR_VREG:
			emit_word(ctx, 0xF033 | ((reg.val & 0xF) << 8));
			break;
		case OPR_ARR:
			emit_arr(ctx, reg, reg_loc);
			emit_word(ctx, 0xF065);
			emit_word(ctx, 0xF029);
			break;
		default:
			codegen_error(ctx, reg_loc, "V register expected");
		}
	} else {
		codegen_error(ctx, dst->loc, "operation is not supported");
	}
}

void emit_uneq_cond(CodegenCtx *ctx, AST *lhs, AST *rhs, uint16_t subi, uint16_t cmpi) {
	AST_Opr opl = lhs->as.opr;

	if (opl.kind == OPR_ARR) {
		emit_arr(ctx, opl, lhs->loc);
	}

	emit_ld(ctx, &vf, rhs);

	if (opl.kind == OPR_ARR) {
		emit_word(ctx, 0xF065);
		emit_word(ctx, subi);
	} else {
		if (opl.kind != OPR_VREG) {
			codegen_error(ctx, lhs->loc, "V register expected");
			return;
		}
		emit_word(ctx, subi | (((opl.val) & 0xF) << 4));
	}

	emit_word(ctx, cmpi);
}

void emit_cond(CodegenCtx *ctx, AST *n) {
	AST *lhs = n->as.cond.lhs;
	AST *rhs = n->as.cond.rhs;

	if (lhs->kind != AST_OPR) {
		codegen_error(ctx, lhs->loc, "operand expected");
		return;
	} else if (rhs->kind != AST_OPR) {
		codegen_error(ctx, rhs->loc, "operand expected");
		return;
	}

	AST_Opr opl = lhs->as.opr;
	AST_Opr opr = rhs->as.opr;

	switch (n->as.cond.op) {
		case COP_EQ: {
			if (opl.kind == OPR_VREG && opr.kind == OPR_VREG) {
				/* 5xy0 - SE Vx, Vy */
				uint16_t inst = 0x5000;
				inst |= (opl.val & 0xF) << 8;
				inst |= (opr.val & 0xF) << 4;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_DT && opr.kind == OPR_VREG) {
				emit_ld(ctx, &vf, lhs);
				uint16_t inst = 0x5F00;
				inst |= (opr.val & 0xF) << 4;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_VREG && opr.kind == OPR_IMM) {
				/* 3xkk - SE Vx, byte */
				uint16_t inst = 0x3000;
				inst |= (opl.val & 0xF) << 8;
				inst |= opr.val & 0xFF;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_DT && opr.kind == OPR_IMM) {
				emit_ld(ctx, &vf, lhs);
				emit_word(ctx, 0x3F00 | (opr.val & 0xFF));
			} else if (opl.kind == OPR_KD && opr.kind == OPR_IMM) {
				/* Ex9E - SKP Vx */
				emit_ld(ctx, &vf, rhs);
				emit_word(ctx, 0xEF9E);
			} else if (opl.kind == OPR_KD && opr.kind == OPR_VREG) {
				emit_word(ctx, 0xE09E | ((opr.val & 0xF) << 8));
			} else if (opl.kind == OPR_ARR && opr.kind == OPR_IMM) {
				emit_arr(ctx, opl, n->loc);
				emit_word(ctx, 0xF065);
				emit_word(ctx, 0x3000 | (opr.val & 0xFF));
			} else {
				codegen_error(ctx, n->loc, "operation is not supported");
			}
		} break;

		case COP_NOT_EQ: {
			if (opl.kind == OPR_VREG && opr.kind == OPR_VREG) {
				/* 9xy0 - SNE Vx, Vy */
				uint16_t inst = 0x9000;
				inst |= (opl.val & 0xF) << 8;
				inst |= (opr.val & 0xF) << 4;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_DT && opr.kind == OPR_VREG) {
				emit_ld(ctx, &vf, lhs);
				uint16_t inst = 0x9F00;
				inst |= (opr.val & 0xF) << 4;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_VREG && opr.kind == OPR_IMM) {
				/* 4xkk - SNE Vx, byte */
				uint16_t inst = 0x4000;
				inst |= (opl.val & 0xF) << 8;
				inst |= opr.val & 0xFF;
				emit_word(ctx, inst);
			} else if (opl.kind == OPR_DT && opr.kind == OPR_IMM) {
				emit_ld(ctx, &vf, lhs);
				emit_word(ctx, 0x4F00 | (opr.val & 0xFF));
			} else if (opl.kind == OPR_KD && opr.kind == OPR_IMM) {
				/* ExA1 - SKNP Vx */
				emit_ld(ctx, &vf, rhs);
				emit_word(ctx, 0xEFA1);
			} else if (opl.kind == OPR_KD && opr.kind == OPR_VREG) {
				emit_word(ctx, 0xE0A1 | ((opr.val & 0xF) << 8));
			} else if (opl.kind == OPR_ARR && opr.kind == OPR_IMM) {
				emit_arr(ctx, opl, n->loc);
				emit_word(ctx, 0xF065);
				emit_word(ctx, 0x4000 | (opr.val & 0xFF));
			} else {
				codegen_error(ctx, n->loc, "operation is not supported");
			}
		} break;

		case COP_GREATER: {
			// a > b
			//   LD vf, b
			//   SUB vf, a
			//   SE vf, 0
			emit_uneq_cond(ctx, lhs, rhs, 0x8F05, 0x3F00);
		} break;

		case COP_LESS: {
			// a < b
			//   LD vf, b
			//   SUBN vf, a
			//   SE vf, 0
			emit_uneq_cond(ctx, lhs, rhs, 0x8F07, 0x3F00);
		} break;

		case COP_GREATER_EQ: {
			// a >= b
			//   LD vf, b
			//   SUBN vf, a
			//   SE vf, 1
			emit_uneq_cond(ctx, lhs, rhs, 0x8F07, 0x3F01);
		} break;

		case COP_LESS_EQ: {
			// a <= b
			//   LD vf, b
			//   SUB vf, a
			//   SE vf, 1
			emit_uneq_cond(ctx, lhs, rhs, 0x8F05, 0x3F01);
		} break;
	}
}

void emit_block(CodegenCtx *ctx, AST *n);

void emit_ifs(CodegenCtx *ctx, AST *n) {
	const size_t max_size = 512;
	size_t jumps[max_size];
	size_t count = 0;
	size_t next_jump;

	while (n) {
		if (n->as.ifs.cond) {
			emit_cond(ctx, n->as.ifs.cond);
			next_jump = emit_jump_placeholder(ctx);
		}

		emit_block(ctx, n->as.ifs.block);

		if (n->as.ifs.next) {
			jumps[count++] = emit_jump_placeholder(ctx);
			assert(count <= max_size);
		}

		if (n->as.ifs.cond) {
			patch_jump_address(ctx, next_jump, ctx->addr);
		}

		n = n->as.ifs.next;
	}

	for (size_t i = 0; i < count; i++) {
		patch_jump_address(ctx, jumps[i], ctx->addr);
	}
}

void emit_block(CodegenCtx *ctx, AST *n) {
	for (AST *c = n->as.block; c; c = c->next) {
		switch (c->kind) {
		case AST_MATH: {
			uint16_t inst = 0;

			if (c->as.math.op == MOP_ASG && c->as.math.rhs->kind == AST_ID) {
				Data *dt = get_data(ctx, c->as.math.rhs->as.id);
				if (!dt) {
					codegen_error(ctx, c->as.math.rhs->loc, "no such data");
					break;
				}
				emit_word(ctx, 0xA000 | (dt->addr & 0xFFF));
				break;
			}

			if (c->as.math.lhs->kind != AST_OPR) {
				codegen_error(ctx, c->as.math.lhs->loc, "operand expected");
				break;
			} else if (c->as.math.rhs->kind != AST_OPR) {
				codegen_error(ctx, c->as.math.rhs->loc, "operand expected");
				break;
			}

			AST_Opr lhs = c->as.math.lhs->as.opr;
			AST_Opr rhs = c->as.math.rhs->as.opr;
			bool arr = lhs.kind == OPR_ARR;
			AST_Opr ov0 = {OPR_VREG};
			AST_Opr slhs = lhs;

			if (c->as.math.op == MOP_ASG) {
				emit_ld(ctx, c->as.math.lhs, c->as.math.rhs);
			} else if (
				(lhs.kind == OPR_VREG || arr) &&
				rhs.kind == OPR_IMM &&
				c->as.math.op == MOP_ADD
			) {
				if (arr) {
					emit_arr(ctx, lhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF065);
					lhs = ov0;
				}

				inst = 0x7000;
				inst |= (lhs.val & 0xF) << 8;
				inst |= rhs.val & 0xFF;
				emit_word(ctx, inst);

				if (arr) {
					emit_arr(ctx, slhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF055);
				}
			} else if (
				(lhs.kind == OPR_VREG || arr) &&
				rhs.kind == OPR_IMM &&
				c->as.math.op == MOP_SUB
			) {
				if (arr) {
					emit_arr(ctx, lhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF065);
					lhs = ov0;
				}

				emit_ld(ctx, &vf, c->as.math.rhs);
				emit_word(ctx, 0x80F5 | ((lhs.val & 0xF) << 8));

				if (arr) {
					emit_arr(ctx, slhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF055);
				}
			} else if (
				(lhs.kind == OPR_VREG || arr) &&
				(rhs.kind == OPR_VREG || rhs.kind == OPR_IMM)
			) {
				if (arr) {
					emit_arr(ctx, lhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF065);
					lhs = ov0;
				}

				inst = 0x8000;
				inst |= (lhs.val & 0xF) << 8;
				if (rhs.kind == OPR_VREG) {
					inst |= (rhs.val & 0xF) << 4;
				} else {
					emit_word(ctx, 0x6000 | (rhs.val & 0xFF));
				}

				switch (c->as.math.op) {
					case MOP_ADD: inst |= 0x4; break;
					case MOP_SUB: inst |= 0x5; break;
					case MOP_AND: inst |= 0x2; break;
					case MOP_OR:  inst |= 0x1; break;
					case MOP_XOR: inst |= 0x3; break;
					default: codegen_error(ctx, c->loc, "unsupported operation");
				}

				emit_word(ctx, inst);

				if (arr) {
					emit_arr(ctx, slhs, c->as.math.lhs->loc);
					emit_word(ctx, 0xF055);
				}
			} else if (lhs.kind == OPR_IREG && rhs.kind == OPR_VREG) {
				/* Fx1E - ADD I, Vx */
				emit_word(ctx, 0xF01E | ((rhs.val & 0xF) << 8));
			} else if (lhs.kind == OPR_IREG && rhs.kind == OPR_IMM) {
				emit_word(ctx, 0x6F00 | (rhs.val & 0xFF));
				emit_word(ctx, 0xFF1E);
			} else {
				codegen_error(ctx, c->loc, "unsupported operation");
			}
		} break;

		case AST_CALL: {
			uint16_t inst = 0x2000;
			Proc *p = get_proc(ctx, c->as.call.id->as.id);
			if (!p) {
				codegen_error(ctx, c->loc, "no such procedure");
				break;
			}
			inst |= p->addr & 0xFFF;
			emit_word(ctx, inst);
		} break;

		case AST_WHILE: {
			uint16_t beg_addr = ctx->addr;
			emit_cond(ctx, c->as.whiles.cond);
			size_t skip_jump = emit_jump_placeholder(ctx);
			emit_block(ctx, c->as.whiles.block);
			emit_jump(ctx, beg_addr);
			patch_jump_address(ctx, skip_jump, ctx->addr);
		} break;

		case AST_LOOP: {
			uint16_t beg_addr = ctx->addr;
			emit_block(ctx, c->as.loop.block);
			emit_jump(ctx, beg_addr);
		} break;

		case AST_IF:
			emit_ifs(ctx, c);
			break;

		case AST_RETURN:
			emit_word(ctx, 0x00EE);
			break;

		case AST_DRAWI: {
			if (c->as.drawi.x->kind != AST_OPR || c->as.drawi.x->as.opr.kind != OPR_VREG)
				codegen_error(ctx, c->as.drawi.x->loc, "V register expected");

			if (c->as.drawi.y->kind != AST_OPR || c->as.drawi.y->as.opr.kind != OPR_VREG)
				codegen_error(ctx, c->as.drawi.y->loc, "V register expected");

			if (c->as.drawi.n->kind != AST_OPR || c->as.drawi.n->as.opr.kind != OPR_IMM)
				codegen_error(ctx, c->as.drawi.n->loc, "immediate value expected");

			if (ctx->failed)
				break;

			uint16_t inst = 0xD000;
			inst |= (c->as.drawi.x->as.opr.val & 0xF) << 8;
			inst |= (c->as.drawi.y->as.opr.val & 0xF) << 4;
			inst |= c->as.drawi.n->as.opr.val & 0xF;
			emit_word(ctx, inst);
		} break;

		case AST_DRAW: {
			Data *dt = get_data(ctx, c->as.draw.data_id->as.id);
			if (!dt) {
				codegen_error(ctx, c->loc, "no such data (1st operand)");
				break;
			}

			AST addr = {
				.kind = AST_OPR,
				.as.opr.kind = OPR_IMM,
				.as.opr.val = dt->addr,
			};

			emit_ld(ctx, &ir, &addr);

			uint16_t inst = 0xD000;
			inst |= (c->as.draw.x->as.opr.val & 0xF) << 8;
			inst |= (c->as.draw.y->as.opr.val & 0xF) << 4;
			inst |= dt->len & 0xF;
			emit_word(ctx, inst);
		} break;

		case AST_CLS:
			emit_word(ctx, 0x00E0);
			break;

		case AST_BLOCK:
			emit_block(ctx, c);
			break;

		case AST_RAND: {
			AST *reg = c->as.rand.reg;
			AST *and = c->as.rand.and;

			if (reg->kind != AST_OPR) {
				codegen_error(ctx, reg->loc, "operand expected");
			} else if (and->kind != AST_OPR) {
				codegen_error(ctx, and->loc, "operand expected");
			}

			if (reg->as.opr.kind != OPR_VREG) {
				codegen_error(ctx, reg->loc, "V register expected");
			} else if (and->as.opr.kind != OPR_IMM) {
				codegen_error(ctx, and->loc, "immediate value expected");
			}

			if (ctx->failed)
				break;

			/* Cxkk - RND Vx, byte */
			uint16_t inst = 0xC000;
			inst |= (reg->as.opr.val & 0xF) << 8;
			inst |= and->as.opr.val & 0xFF;
			emit_word(ctx, inst);
		} break;

		case AST_WITH: {
			for (AST *k = c->as.with.maps; k; k = k->next) {
				emit_ld(ctx, k->as.map.reg, k->as.map.arr);
			}

			emit_block(ctx, c->as.with.block);

			for (AST *k = c->as.with.maps; k; k = k->next) {
				emit_ld(ctx, k->as.map.arr, k->as.map.reg);
			}
		} break;

		case AST_INCLUDE:
		case AST_MACRO:
		case AST_ALIAS:
			break;

		case AST_BCD: {
			AST *reg = c->as.bcd.reg;

			if (reg->kind != AST_OPR)
				codegen_error(ctx, reg->loc, "operand expected");

			if (reg->as.opr.kind != OPR_VREG)
				codegen_error(ctx, reg->loc, "V register expected");

			if (ctx->failed)
				break;

			/* Fx33 - LD B, Vx */
			emit_word(ctx, 0xF033 | ((reg->as.opr.val & 0xF) << 8));
		} break;

		default:;
		}
	}
}

void throw_id_err(CodegenCtx *ctx, Location loc, char *id) {
	char msg[1024];
	sprintf(msg, "identifier `%s` is already declared", id);
	codegen_error(ctx, loc, msg);
}

void emit_bytes(CodegenCtx *ctx, AST *n) {
	if (get_data(ctx, n->as.bytes.id))
		throw_id_err(ctx, n->loc, n->as.bytes.id);

	if (n->as.bytes.count->kind != AST_OPR)
		codegen_error(ctx, n->as.bytes.count->loc, "immediate value expected");

	if (n->as.bytes.count->as.opr.kind != OPR_IMM)
		codegen_error(ctx, n->as.bytes.count->loc, "immediate value expected");

	if (ctx->failed)
		return;

	size_t count = n->as.bytes.count->as.opr.val;
	Data data = {n->as.bytes.id, ctx->addr, count};
	da_append(&ctx->data, data);

	for (size_t i = 0; i < count; i++) {
		if (n->as.bytes.data) {
			push_byte(ctx, n->as.bytes.data[i]);
		} else {
			push_byte(ctx, 0);
		}
		ctx->addr++;
	}

	if (count % 2 != 0) {
		push_byte(ctx, 0);
		ctx->addr++;
	}
}

void emit_proc(CodegenCtx *ctx, AST *n) {
	if (get_proc(ctx, n->as.proc.id))
		throw_id_err(ctx, n->loc, n->as.proc.id);

	Proc proc = {n->as.proc.id, ctx->addr};
	da_append(&ctx->proc, proc);
	ctx->cur_proc = &proc;
	emit_block(ctx, n->as.proc.block);
	emit_word(ctx, 0x00EE);
}

typedef struct {
	bool failed;
	const char *message;
	size_t bytes_count;
} EmitInfo;

EmitInfo emit_prog(FILE *f, AST *n, bool failed) {
	CodegenCtx ctx = {0};
	ctx.addr = 0x200;
	ctx.failed = failed;
	emit_word(&ctx, 0);

	for (AST *c = n->as.prog; c; c = c->next) {
		switch (c->kind) {
			case AST_PROC:  emit_proc(&ctx, c);  break;
			case AST_BYTES: emit_bytes(&ctx, c); break;
			case AST_ALIAS:                      break;
		}
	}

	if (ctx.failed) {
		return (EmitInfo){true, NULL, 0};
	}

	Proc *mproc = get_proc(&ctx, "main");
	if (!mproc) return (EmitInfo){true, "no main procedure"};

	uint16_t call_main = 0x2000 | (mproc->addr & 0xFFF);
	ctx.bytes.items[0] = (call_main >> 8) & 0xFF;
	ctx.bytes.items[1] = call_main & 0xFF;

	fwrite(
		ctx.bytes.items, 1,
		ctx.bytes.count, f
	);

	return (EmitInfo){
		false,
		NULL,
		ctx.bytes.count
	};
}
