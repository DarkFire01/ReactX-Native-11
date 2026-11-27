/*
 * PROJECT:     ReactX Media Foundation
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Topology, loader, session, clock and sample grabber declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include "mf.hpp"

/* topology.cpp */

/* The node object behind an IMFTopologyNode, when the node is one of ours */
class RxTopologyNode;

_Ret_maybenull_
RxTopologyNode*
RxMfFindNode(
    _In_ IMFTopologyNode* Node);

/* Stream sink an output node holds as its object */
HRESULT
RxMfGetOutputStreamSink(
    _In_ IMFTopologyNode* Node,
    _COM_Outptr_ IMFStreamSink** StreamSink);

/* topoloader.cpp */

/* Whether Type holds every item of Items with the same value */
BOOLEAN
RxMfTypeHasItems(
    _In_ IMFMediaType* Type,
    _In_ IMFMediaType* Items);

/* MFT categories to look for a converter in, best first */
VOID
RxMfConverterCategories(
    _In_ REFGUID Major,
    _Out_writes_(2) GUID* Categories);
