/*
 * PROJECT:     ReactX HLSL compiler
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Container checksums, MD5 rounds with the DXBC style length block
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "precomp.hpp"

/* RFC 1321 round constants and shift amounts */
static const UINT HcMd5Sine[64] =
{
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};

static const BYTE HcMd5Shift[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };

static VOID
HcMd5Block(
    _Inout_updates_(4) UINT* State,
    _In_reads_bytes_(64) const BYTE* Block)
{
    UINT Words[16];
    UINT A = State[0];
    UINT B = State[1];
    UINT C = State[2];
    UINT D = State[3];

    memcpy(Words, Block, sizeof(Words));
    for (UINT Step = 0; Step < 64; Step++)
    {
        UINT Round = Step / 16;
        UINT Mix;
        UINT Pick;
        UINT Next;

        if (Round == 0)
        {
            Mix = (B & C) | (~B & D);
            Pick = Step;
        }
        else if (Round == 1)
        {
            Mix = (D & B) | (~D & C);
            Pick = (5 * Step + 1) & 15;
        }
        else if (Round == 2)
        {
            Mix = B ^ C ^ D;
            Pick = (3 * Step + 5) & 15;
        }
        else
        {
            Mix = C ^ (B | ~D);
            Pick = (7 * Step) & 15;
        }

        Next = A + Mix + HcMd5Sine[Step] + Words[Pick];
        A = D;
        D = C;
        C = B;
        B = B + _rotl(Next, HcMd5Shift[Round * 4 + (Step & 3)]);
    }

    State[0] += A;
    State[1] += B;
    State[2] += C;
    State[3] += D;
}

/* Hashes Data with the bit count stored in the first and last words of the closing block */
static VOID
HcHashWithLengthWords(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _In_ UINT LeadWord,
    _In_ UINT TrailWord,
    _Out_writes_bytes_(16) BYTE* Digest)
{
    UINT State[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    BYTE Tail[64];
    UINT Whole = Size & ~63u;
    UINT Left = Size - Whole;

    for (UINT Offset = 0; Offset < Whole; Offset += 64)
        HcMd5Block(State, Data + Offset);

    memset(Tail, 0, sizeof(Tail));
    if (Left < 56)
    {
        memcpy(Tail, &LeadWord, sizeof(LeadWord));
        memcpy(Tail + 4, Data + Whole, Left);
        Tail[4 + Left] = 0x80;
        memcpy(Tail + 60, &TrailWord, sizeof(TrailWord));
        HcMd5Block(State, Tail);
    }
    else
    {
        memcpy(Tail, Data + Whole, Left);
        Tail[Left] = 0x80;
        HcMd5Block(State, Tail);

        memset(Tail, 0, sizeof(Tail));
        memcpy(Tail, &LeadWord, sizeof(LeadWord));
        memcpy(Tail + 60, &TrailWord, sizeof(TrailWord));
        HcMd5Block(State, Tail);
    }

    memcpy(Digest, State, sizeof(State));
}

VOID
HcHashRetailData(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest)
{
    HcHashWithLengthWords(Data, Size, Size * 8, (Size * 2) | 1, Digest);
}

VOID
HcHashDebugData(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest)
{
    HcHashWithLengthWords(Data, Size, (Size * 16) | 0xF, (Size * 4) | 0x10000000, Digest);
}

VOID
HcHashMd5(
    _In_reads_bytes_(Size) const BYTE* Data,
    _In_ UINT Size,
    _Out_writes_bytes_(16) BYTE* Digest)
{
    UINT State[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    BYTE Tail[128];
    UINT Whole = Size & ~63u;
    UINT Left = Size - Whole;
    UINT TailSize = Left < 56 ? 64 : 128;
    UINT64 Bits = (UINT64)Size * 8;

    for (UINT Offset = 0; Offset < Whole; Offset += 64)
        HcMd5Block(State, Data + Offset);

    memset(Tail, 0, sizeof(Tail));
    memcpy(Tail, Data + Whole, Left);
    Tail[Left] = 0x80;
    memcpy(Tail + TailSize - 8, &Bits, sizeof(Bits));
    for (UINT Offset = 0; Offset < TailSize; Offset += 64)
        HcMd5Block(State, Tail + Offset);

    memcpy(Digest, State, sizeof(State));
}
