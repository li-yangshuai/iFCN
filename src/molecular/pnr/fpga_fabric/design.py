"""Primitive-gate operations shared with the MolFCN Verilog front end."""

import operator


# Four data bits per operand, one carry and three auxiliary pins.
ROWS = 1 << 12
MASK = (1 << ROWS) - 1
GATES = {"$_AND_": operator.and_, "$_OR_": operator.or_, "$_XOR_": operator.xor,
         "$_NOT_": operator.invert, "$_BUF_": lambda a: a,
         "$_XNOR_": lambda a, b: ~(a ^ b), "$_NAND_": lambda a, b: ~(a & b),
         "$_NOR_": lambda a, b: ~(a | b), "$_ANDNOT_": lambda a, b: a & ~b,
         "$_ORNOT_": lambda a, b: a | ~b, "$_MUX_": lambda a, b, s: (a & ~s) | (b & s)}


def native_column(bit, mask=MASK):
    """Truth vector of one native input over all frame addresses."""
    return mask ^ (mask // ((1 << (1 << bit)) + 1))
