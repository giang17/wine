/*
 * Windows.Data.Xml.Dom runtime classes on top of the MSXML 6.0 DOM
 *
 * Copyright 2026 Giang Nguyen
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#define COBJMACROS

#include <stdarg.h>
#include <libxml/xmlerror.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "ole2.h"
#include "oaidl.h"
#include "objidl.h"
#include "propidl.h"
#include "ocidl.h"
#include "olectl.h"
#include "servprov.h"
#include "urlmon.h"
#include "dispex.h"
#include "msxml.h"
#include "msxml2.h"
#include "msxml6.h"
#include "xmlparser.h"

/* The interfaces of the Windows Runtime headers below are not in libuuid. */
#include "initguid.h"
#include "roapi.h"
#include "winstring.h"
#include "activation.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.h"
#define WIDL_using_Windows_Data_Xml_Dom
#include "windows.data.xml.dom.h"

#include "msxml_dispex.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

/* The document object of Windows.Data.Xml.Dom.XmlDocument and the node objects it hands out
 * are wrappers around MSXML 6.0 DOM nodes. One wrapper type serves every node type; which
 * interfaces it answers depends on the type of the wrapped node, as on Windows. */
struct xml_node
{
    IXmlNode IXmlNode_iface;
    IXmlNodeSelector IXmlNodeSelector_iface;
    IXmlNodeSerializer IXmlNodeSerializer_iface;
    IXmlDocument IXmlDocument_iface;
    IXmlDocumentIO IXmlDocumentIO_iface;
    IXmlDocumentIO2 IXmlDocumentIO2_iface;
    IXmlElement IXmlElement_iface;
    IXmlAttribute IXmlAttribute_iface;
    IXmlCharacterData IXmlCharacterData_iface;
    IXmlText IXmlText_iface;
    IXmlProcessingInstruction IXmlProcessingInstruction_iface;
    IXmlDocumentType IXmlDocumentType_iface;
    LONG ref;

    DOMNodeType type;
    IXMLDOMNode *node;
};

struct xml_node_list
{
    IXmlNodeList IXmlNodeList_iface;
    LONG ref;

    IXMLDOMNodeList *list;
};

static const IXmlNodeVtbl xml_node_vtbl;
static const IXmlNodeListVtbl xml_node_list_vtbl;

static HRESULT xml_node_create(IXMLDOMNode *node, REFIID iid, void **out);

static HRESULT hstring_from_bstr(BSTR str, HSTRING *out)
{
    return WindowsCreateString(str, SysStringLen(str), out);
}

static BSTR bstr_from_hstring(HSTRING str)
{
    UINT32 len;
    const WCHAR *buffer = WindowsGetStringRawBuffer(str, &len);
    return SysAllocStringLen(buffer, len);
}

static HRESULT bstr_to_hstring(HRESULT hr, BSTR str, HSTRING *out)
{
    if (hr == S_OK) hr = hstring_from_bstr(str, out);
    else if (hr == S_FALSE)
    {
        *out = NULL;
        hr = S_OK;
    }
    SysFreeString(str);
    return hr;
}

/* Windows.Foundation.IReference<String>, as NodeValue, NamespaceUri, LocalName and Prefix
 * return it */
static HRESULT inspectable_from_bstr(BSTR str, IInspectable **out)
{
    const WCHAR *class_name = RuntimeClass_Windows_Foundation_PropertyValue;
    IPropertyValueStatics *statics;
    HSTRING_HEADER header;
    HSTRING name, value;
    HRESULT hr;

    *out = NULL;
    if (!str) return S_OK;

    WindowsCreateStringReference(class_name, wcslen(class_name), &header, &name);
    if (FAILED(hr = RoGetActivationFactory(name, &IID_IPropertyValueStatics, (void **)&statics)))
        return hr;
    if (SUCCEEDED(hr = hstring_from_bstr(str, &value)))
    {
        hr = IPropertyValueStatics_CreateString(statics, value, out);
        WindowsDeleteString(value);
    }
    IPropertyValueStatics_Release(statics);
    return hr;
}

static HRESULT bstr_from_inspectable(IInspectable *value, BSTR *out)
{
    IPropertyValue *propval;
    HSTRING str;
    HRESULT hr;

    *out = NULL;
    if (!value) return S_OK;

    if (FAILED(IInspectable_QueryInterface(value, &IID_IPropertyValue, (void **)&propval)))
        return E_INVALIDARG;
    if (SUCCEEDED(hr = IPropertyValue_GetString(propval, &str)))
    {
        if (!(*out = bstr_from_hstring(str))) hr = E_OUTOFMEMORY;
        WindowsDeleteString(str);
    }
    IPropertyValue_Release(propval);
    return hr;
}

static HRESULT bstr_to_inspectable(HRESULT hr, BSTR str, IInspectable **out)
{
    *out = NULL;
    if (hr == S_OK && str && *str) hr = inspectable_from_bstr(str, out);
    else if (SUCCEEDED(hr)) hr = S_OK;
    SysFreeString(str);
    return hr;
}

/* Wraps the result of an MSXML call that hands out a node: S_FALSE (no node) is S_OK with
 * a NULL object. Releases the MSXML node. */
static HRESULT wrap_node(HRESULT hr, IXMLDOMNode *node, REFIID iid, void **out)
{
    *out = NULL;
    if (hr == S_OK && node) hr = xml_node_create(node, iid, out);
    else if (SUCCEEDED(hr)) hr = S_OK;
    if (node) IXMLDOMNode_Release(node);
    return hr;
}

static HRESULT xml_node_list_create(IXMLDOMNodeList *list, IXmlNodeList **out)
{
    struct xml_node_list *impl;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IXmlNodeList_iface.lpVtbl = &xml_node_list_vtbl;
    impl->ref = 1;
    IXMLDOMNodeList_AddRef((impl->list = list));
    *out = &impl->IXmlNodeList_iface;
    return S_OK;
}

static HRESULT wrap_node_list(HRESULT hr, IXMLDOMNodeList *list, IXmlNodeList **out)
{
    *out = NULL;
    if (hr == S_OK && list) hr = xml_node_list_create(list, out);
    else if (SUCCEEDED(hr)) hr = S_OK;
    if (list) IXMLDOMNodeList_Release(list);
    return hr;
}

static inline struct xml_node *impl_from_IXmlNode(IXmlNode *iface)
{
    return CONTAINING_RECORD(iface, struct xml_node, IXmlNode_iface);
}

/* The MSXML node behind a node object of this module, for the methods that take one. */
static IXMLDOMNode *unsafe_domnode_from_inspectable(void *iface)
{
    IXmlNode *node;
    IXMLDOMNode *ret = NULL;

    if (!iface) return NULL;
    if (FAILED(IInspectable_QueryInterface((IInspectable *)iface, &IID_IXmlNode, (void **)&node)))
        return NULL;
    if (node->lpVtbl == &xml_node_vtbl) ret = impl_from_IXmlNode(node)->node;
    else FIXME("node %p is not from this module.\n", iface);
    IXmlNode_Release(node);
    return ret;
}

static const WCHAR *runtime_class_name(DOMNodeType type)
{
    switch (type)
    {
    case NODE_ELEMENT: return RuntimeClass_Windows_Data_Xml_Dom_XmlElement;
    case NODE_ATTRIBUTE: return RuntimeClass_Windows_Data_Xml_Dom_XmlAttribute;
    case NODE_TEXT: return RuntimeClass_Windows_Data_Xml_Dom_XmlText;
    case NODE_CDATA_SECTION: return RuntimeClass_Windows_Data_Xml_Dom_XmlCDataSection;
    case NODE_ENTITY_REFERENCE: return RuntimeClass_Windows_Data_Xml_Dom_XmlEntityReference;
    case NODE_ENTITY: return RuntimeClass_Windows_Data_Xml_Dom_DtdEntity;
    case NODE_PROCESSING_INSTRUCTION: return RuntimeClass_Windows_Data_Xml_Dom_XmlProcessingInstruction;
    case NODE_COMMENT: return RuntimeClass_Windows_Data_Xml_Dom_XmlComment;
    case NODE_DOCUMENT: return RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;
    case NODE_DOCUMENT_TYPE: return RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentType;
    case NODE_DOCUMENT_FRAGMENT: return RuntimeClass_Windows_Data_Xml_Dom_XmlDocumentFragment;
    case NODE_NOTATION: return RuntimeClass_Windows_Data_Xml_Dom_DtdNotation;
    default: return NULL;
    }
}

static HRESULT WINAPI xml_node_QueryInterface(IXmlNode *iface, REFIID iid, void **out)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IXmlNode))
        *out = &impl->IXmlNode_iface;
    else if (IsEqualGUID(iid, &IID_IXmlNodeSelector))
        *out = &impl->IXmlNodeSelector_iface;
    else if (IsEqualGUID(iid, &IID_IXmlNodeSerializer))
        *out = &impl->IXmlNodeSerializer_iface;
    else switch (impl->type)
    {
    case NODE_DOCUMENT:
        if (IsEqualGUID(iid, &IID_IXmlDocument)) *out = &impl->IXmlDocument_iface;
        else if (IsEqualGUID(iid, &IID_IXmlDocumentIO)) *out = &impl->IXmlDocumentIO_iface;
        else if (IsEqualGUID(iid, &IID_IXmlDocumentIO2)) *out = &impl->IXmlDocumentIO2_iface;
        break;
    case NODE_ELEMENT:
        if (IsEqualGUID(iid, &IID_IXmlElement)) *out = &impl->IXmlElement_iface;
        break;
    case NODE_ATTRIBUTE:
        if (IsEqualGUID(iid, &IID_IXmlAttribute)) *out = &impl->IXmlAttribute_iface;
        break;
    case NODE_CDATA_SECTION:
        /* IXmlCDataSection has no methods of its own. */
        if (IsEqualGUID(iid, &IID_IXmlCDataSection)) *out = &impl->IXmlNode_iface;
        /* fall through */
    case NODE_TEXT:
        if (IsEqualGUID(iid, &IID_IXmlText)) *out = &impl->IXmlText_iface;
        else if (IsEqualGUID(iid, &IID_IXmlCharacterData)) *out = &impl->IXmlCharacterData_iface;
        break;
    case NODE_COMMENT:
        if (IsEqualGUID(iid, &IID_IXmlComment)) *out = &impl->IXmlNode_iface;
        else if (IsEqualGUID(iid, &IID_IXmlCharacterData)) *out = &impl->IXmlCharacterData_iface;
        break;
    case NODE_PROCESSING_INSTRUCTION:
        if (IsEqualGUID(iid, &IID_IXmlProcessingInstruction)) *out = &impl->IXmlProcessingInstruction_iface;
        break;
    case NODE_DOCUMENT_FRAGMENT:
        if (IsEqualGUID(iid, &IID_IXmlDocumentFragment)) *out = &impl->IXmlNode_iface;
        break;
    case NODE_ENTITY_REFERENCE:
        if (IsEqualGUID(iid, &IID_IXmlEntityReference)) *out = &impl->IXmlNode_iface;
        break;
    case NODE_DOCUMENT_TYPE:
        if (IsEqualGUID(iid, &IID_IXmlDocumentType)) *out = &impl->IXmlDocumentType_iface;
        break;
    default:
        break;
    }

    if (!*out)
    {
        WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI xml_node_AddRef(IXmlNode *iface)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    ULONG ref = InterlockedIncrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI xml_node_Release(IXmlNode *iface)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    TRACE("iface %p, ref %lu.\n", iface, ref);

    if (!ref)
    {
        IXMLDOMNode_Release(impl->node);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI xml_node_GetIids(IXmlNode *iface, ULONG *iid_count, IID **iids)
{
    FIXME("iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids);
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_node_GetRuntimeClassName(IXmlNode *iface, HSTRING *class_name)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    const WCHAR *name = runtime_class_name(impl->type);

    TRACE("iface %p, class_name %p.\n", iface, class_name);

    if (!name) return E_NOTIMPL;
    return WindowsCreateString(name, wcslen(name), class_name);
}

static HRESULT WINAPI xml_node_GetTrustLevel(IXmlNode *iface, TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    *trust_level = BaseTrust;
    return S_OK;
}

#define DEFINE_XML_NODE_IINSPECTABLE(pfx, iface_type)                                              \
    static inline struct xml_node *impl_from_##iface_type(iface_type *iface)                       \
    {                                                                                              \
        return CONTAINING_RECORD(iface, struct xml_node, iface_type##_iface);                      \
    }                                                                                              \
    static HRESULT WINAPI pfx##_QueryInterface(iface_type *iface, REFIID iid, void **out)          \
    {                                                                                              \
        return xml_node_QueryInterface(&impl_from_##iface_type(iface)->IXmlNode_iface, iid, out);  \
    }                                                                                              \
    static ULONG WINAPI pfx##_AddRef(iface_type *iface)                                            \
    {                                                                                              \
        return xml_node_AddRef(&impl_from_##iface_type(iface)->IXmlNode_iface);                    \
    }                                                                                              \
    static ULONG WINAPI pfx##_Release(iface_type *iface)                                           \
    {                                                                                              \
        return xml_node_Release(&impl_from_##iface_type(iface)->IXmlNode_iface);                   \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetIids(iface_type *iface, ULONG *iid_count, IID **iids)           \
    {                                                                                              \
        return xml_node_GetIids(&impl_from_##iface_type(iface)->IXmlNode_iface, iid_count, iids);  \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetRuntimeClassName(iface_type *iface, HSTRING *class_name)        \
    {                                                                                              \
        return xml_node_GetRuntimeClassName(&impl_from_##iface_type(iface)->IXmlNode_iface, class_name); \
    }                                                                                              \
    static HRESULT WINAPI pfx##_GetTrustLevel(iface_type *iface, TrustLevel *trust_level)          \
    {                                                                                              \
        return xml_node_GetTrustLevel(&impl_from_##iface_type(iface)->IXmlNode_iface, trust_level); \
    }

static HRESULT WINAPI xml_node_get_NodeValue(IXmlNode *iface, IInspectable **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    VARIANT var;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    *value = NULL;
    VariantInit(&var);
    if (FAILED(hr = IXMLDOMNode_get_nodeValue(impl->node, &var))) return hr;
    if (V_VT(&var) == VT_BSTR) hr = inspectable_from_bstr(V_BSTR(&var), value);
    else hr = S_OK;
    VariantClear(&var);
    return hr;
}

static HRESULT WINAPI xml_node_put_NodeValue(IXmlNode *iface, IInspectable *value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    VARIANT var;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, value %p.\n", iface, value);

    if (FAILED(hr = bstr_from_inspectable(value, &str))) return hr;
    V_VT(&var) = VT_BSTR;
    V_BSTR(&var) = str;
    hr = IXMLDOMNode_put_nodeValue(impl->node, var);
    SysFreeString(str);
    return hr;
}

static HRESULT WINAPI xml_node_get_NodeType(IXmlNode *iface, NodeType *value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    TRACE("iface %p, value %p.\n", iface, value);
    *value = (NodeType)impl->type;
    return S_OK;
}

static HRESULT WINAPI xml_node_get_NodeName(IXmlNode *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_nodeName(impl->node, &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_node_get_ParentNode(IXmlNode *iface, IXmlNode **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_parentNode(impl->node, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)value);
}

static HRESULT WINAPI xml_node_get_ChildNodes(IXmlNode *iface, IXmlNodeList **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNodeList *list = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_childNodes(impl->node, &list);
    return wrap_node_list(hr, list, value);
}

static HRESULT WINAPI xml_node_get_FirstChild(IXmlNode *iface, IXmlNode **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_firstChild(impl->node, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)value);
}

static HRESULT WINAPI xml_node_get_LastChild(IXmlNode *iface, IXmlNode **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_lastChild(impl->node, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)value);
}

static HRESULT WINAPI xml_node_get_PreviousSibling(IXmlNode *iface, IXmlNode **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_previousSibling(impl->node, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)value);
}

static HRESULT WINAPI xml_node_get_NextSibling(IXmlNode *iface, IXmlNode **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_nextSibling(impl->node, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)value);
}

static HRESULT WINAPI xml_node_get_Attributes(IXmlNode *iface, IXmlNamedNodeMap **value)
{
    FIXME("iface %p, value %p stub!\n", iface, value);
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_node_HasChildNodes(IXmlNode *iface, boolean *value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    VARIANT_BOOL ret = VARIANT_FALSE;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_hasChildNodes(impl->node, &ret);
    *value = ret == VARIANT_TRUE;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_node_get_OwnerDocument(IXmlNode *iface, IXmlDocument **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMDocument *doc = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    /* get_ownerDocument() gives a document itself as its owner; Windows.Data.Xml.Dom gives none. */
    if (impl->type == NODE_DOCUMENT)
    {
        *value = NULL;
        return S_OK;
    }
    hr = IXMLDOMNode_get_ownerDocument(impl->node, &doc);
    return wrap_node(hr, (IXMLDOMNode *)doc, &IID_IXmlDocument, (void **)value);
}

static HRESULT WINAPI xml_node_InsertBefore(IXmlNode *iface, IXmlNode *new_child, IXmlNode *reference_child,
                                            IXmlNode **inserted_child)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *child = unsafe_domnode_from_inspectable(new_child), *node = NULL;
    VARIANT ref;
    HRESULT hr;

    TRACE("iface %p, new_child %p, reference_child %p, inserted_child %p.\n", iface, new_child,
          reference_child, inserted_child);

    *inserted_child = NULL;
    if (!child) return E_INVALIDARG;
    V_VT(&ref) = VT_NULL;
    if (reference_child)
    {
        V_VT(&ref) = VT_UNKNOWN;
        if (!(V_UNKNOWN(&ref) = (IUnknown *)unsafe_domnode_from_inspectable(reference_child)))
            return E_INVALIDARG;
    }
    hr = IXMLDOMNode_insertBefore(impl->node, child, ref, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)inserted_child);
}

static HRESULT WINAPI xml_node_ReplaceChild(IXmlNode *iface, IXmlNode *new_child, IXmlNode *reference_child,
                                            IXmlNode **previous_child)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *child = unsafe_domnode_from_inspectable(new_child), *node = NULL;
    IXMLDOMNode *old = unsafe_domnode_from_inspectable(reference_child);
    HRESULT hr;

    TRACE("iface %p, new_child %p, reference_child %p, previous_child %p.\n", iface, new_child,
          reference_child, previous_child);

    *previous_child = NULL;
    if (!child || !old) return E_INVALIDARG;
    hr = IXMLDOMNode_replaceChild(impl->node, child, old, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)previous_child);
}

static HRESULT WINAPI xml_node_RemoveChild(IXmlNode *iface, IXmlNode *child_node, IXmlNode **removed_child)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *child = unsafe_domnode_from_inspectable(child_node), *node = NULL;
    HRESULT hr;

    TRACE("iface %p, child_node %p, removed_child %p.\n", iface, child_node, removed_child);

    *removed_child = NULL;
    if (!child) return E_INVALIDARG;
    hr = IXMLDOMNode_removeChild(impl->node, child, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)removed_child);
}

static HRESULT WINAPI xml_node_AppendChild(IXmlNode *iface, IXmlNode *new_child, IXmlNode **appended_child)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *child = unsafe_domnode_from_inspectable(new_child), *node = NULL;
    HRESULT hr;

    TRACE("iface %p, new_child %p, appended_child %p.\n", iface, new_child, appended_child);

    *appended_child = NULL;
    if (!child) return E_INVALIDARG;
    hr = IXMLDOMNode_appendChild(impl->node, child, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)appended_child);
}

static HRESULT WINAPI xml_node_CloneNode(IXmlNode *iface, boolean deep, IXmlNode **new_node)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;

    TRACE("iface %p, deep %d, new_node %p.\n", iface, deep, new_node);

    hr = IXMLDOMNode_cloneNode(impl->node, deep ? VARIANT_TRUE : VARIANT_FALSE, &node);
    return wrap_node(hr, node, &IID_IXmlNode, (void **)new_node);
}

static HRESULT WINAPI xml_node_get_NamespaceUri(IXmlNode *iface, IInspectable **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_namespaceURI(impl->node, &str);
    return bstr_to_inspectable(hr, str, value);
}

static HRESULT WINAPI xml_node_get_LocalName(IXmlNode *iface, IInspectable **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_baseName(impl->node, &str);
    return bstr_to_inspectable(hr, str, value);
}

static HRESULT WINAPI xml_node_get_Prefix(IXmlNode *iface, IInspectable **value)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_prefix(impl->node, &str);
    return bstr_to_inspectable(hr, str, value);
}

static HRESULT WINAPI xml_node_Normalize(IXmlNode *iface)
{
    struct xml_node *impl = impl_from_IXmlNode(iface);
    IXMLDOMElement *element;
    HRESULT hr = S_OK;

    TRACE("iface %p.\n", iface);

    if (SUCCEEDED(IXMLDOMNode_QueryInterface(impl->node, &IID_IXMLDOMElement, (void **)&element)))
    {
        hr = IXMLDOMElement_normalize(element);
        IXMLDOMElement_Release(element);
    }
    else FIXME("not implemented for node type %d.\n", impl->type);
    return hr;
}

static HRESULT WINAPI xml_node_put_Prefix(IXmlNode *iface, IInspectable *value)
{
    FIXME("iface %p, value %p stub!\n", iface, value);
    return E_NOTIMPL;
}

static const IXmlNodeVtbl xml_node_vtbl =
{
    xml_node_QueryInterface,
    xml_node_AddRef,
    xml_node_Release,
    /* IInspectable methods */
    xml_node_GetIids,
    xml_node_GetRuntimeClassName,
    xml_node_GetTrustLevel,
    /* IXmlNode methods */
    xml_node_get_NodeValue,
    xml_node_put_NodeValue,
    xml_node_get_NodeType,
    xml_node_get_NodeName,
    xml_node_get_ParentNode,
    xml_node_get_ChildNodes,
    xml_node_get_FirstChild,
    xml_node_get_LastChild,
    xml_node_get_PreviousSibling,
    xml_node_get_NextSibling,
    xml_node_get_Attributes,
    xml_node_HasChildNodes,
    xml_node_get_OwnerDocument,
    xml_node_InsertBefore,
    xml_node_ReplaceChild,
    xml_node_RemoveChild,
    xml_node_AppendChild,
    xml_node_CloneNode,
    xml_node_get_NamespaceUri,
    xml_node_get_LocalName,
    xml_node_get_Prefix,
    xml_node_Normalize,
    xml_node_put_Prefix,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_node_selector, IXmlNodeSelector)

static HRESULT select_with_namespaces(struct xml_node *impl, HSTRING xpath, IInspectable *namespaces,
                                      BOOL single, void **out)
{
    IXMLDOMDocument2 *doc2 = NULL;
    IXMLDOMDocument *doc = NULL;
    BSTR path, ns = NULL;
    VARIANT old;
    HRESULT hr;

    *out = NULL;
    VariantInit(&old);
    if (FAILED(hr = bstr_from_inspectable(namespaces, &ns))) return hr;
    if (ns)
    {
        if (impl->type == NODE_DOCUMENT)
            hr = IXMLDOMNode_QueryInterface(impl->node, &IID_IXMLDOMDocument2, (void **)&doc2);
        else if ((hr = IXMLDOMNode_get_ownerDocument(impl->node, &doc)) == S_OK)
        {
            hr = IXMLDOMDocument_QueryInterface(doc, &IID_IXMLDOMDocument2, (void **)&doc2);
            IXMLDOMDocument_Release(doc);
        }
        if (hr == S_OK && SUCCEEDED(hr = IXMLDOMDocument2_getProperty(doc2, (BSTR)L"SelectionNamespaces", &old)))
        {
            VARIANT var;
            V_VT(&var) = VT_BSTR;
            V_BSTR(&var) = ns;
            hr = IXMLDOMDocument2_setProperty(doc2, (BSTR)L"SelectionNamespaces", var);
        }
        if (FAILED(hr))
        {
            if (doc2) IXMLDOMDocument2_Release(doc2);
            SysFreeString(ns);
            VariantClear(&old);
            return hr == S_FALSE ? E_FAIL : hr;
        }
    }

    if (!(path = bstr_from_hstring(xpath))) hr = E_OUTOFMEMORY;
    else if (single)
    {
        IXMLDOMNode *node = NULL;
        hr = IXMLDOMNode_selectSingleNode(impl->node, path, &node);
        hr = wrap_node(hr, node, &IID_IXmlNode, out);
    }
    else
    {
        IXMLDOMNodeList *list = NULL;
        hr = IXMLDOMNode_selectNodes(impl->node, path, &list);
        hr = wrap_node_list(hr, list, (IXmlNodeList **)out);
    }
    SysFreeString(path);

    if (doc2)
    {
        IXMLDOMDocument2_setProperty(doc2, (BSTR)L"SelectionNamespaces", old);
        IXMLDOMDocument2_Release(doc2);
    }
    SysFreeString(ns);
    VariantClear(&old);
    return hr;
}

static HRESULT WINAPI xml_node_selector_SelectSingleNode(IXmlNodeSelector *iface, HSTRING xpath, IXmlNode **node)
{
    struct xml_node *impl = impl_from_IXmlNodeSelector(iface);
    TRACE("iface %p, xpath %s, node %p.\n", iface, debugstr_hstring(xpath), node);
    return select_with_namespaces(impl, xpath, NULL, TRUE, (void **)node);
}

static HRESULT WINAPI xml_node_selector_SelectNodes(IXmlNodeSelector *iface, HSTRING xpath, IXmlNodeList **node_list)
{
    struct xml_node *impl = impl_from_IXmlNodeSelector(iface);
    TRACE("iface %p, xpath %s, node_list %p.\n", iface, debugstr_hstring(xpath), node_list);
    return select_with_namespaces(impl, xpath, NULL, FALSE, (void **)node_list);
}

static HRESULT WINAPI xml_node_selector_SelectSingleNodeNS(IXmlNodeSelector *iface, HSTRING xpath,
                                                           IInspectable *namespaces, IXmlNode **node)
{
    struct xml_node *impl = impl_from_IXmlNodeSelector(iface);
    TRACE("iface %p, xpath %s, namespaces %p, node %p.\n", iface, debugstr_hstring(xpath), namespaces, node);
    return select_with_namespaces(impl, xpath, namespaces, TRUE, (void **)node);
}

static HRESULT WINAPI xml_node_selector_SelectNodesNS(IXmlNodeSelector *iface, HSTRING xpath,
                                                      IInspectable *namespaces, IXmlNodeList **node_list)
{
    struct xml_node *impl = impl_from_IXmlNodeSelector(iface);
    TRACE("iface %p, xpath %s, namespaces %p, node_list %p.\n", iface, debugstr_hstring(xpath), namespaces,
          node_list);
    return select_with_namespaces(impl, xpath, namespaces, FALSE, (void **)node_list);
}

static const IXmlNodeSelectorVtbl xml_node_selector_vtbl =
{
    xml_node_selector_QueryInterface,
    xml_node_selector_AddRef,
    xml_node_selector_Release,
    /* IInspectable methods */
    xml_node_selector_GetIids,
    xml_node_selector_GetRuntimeClassName,
    xml_node_selector_GetTrustLevel,
    /* IXmlNodeSelector methods */
    xml_node_selector_SelectSingleNode,
    xml_node_selector_SelectNodes,
    xml_node_selector_SelectSingleNodeNS,
    xml_node_selector_SelectNodesNS,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_node_serializer, IXmlNodeSerializer)

/* get_xml() of a document ends with a line break, puts one after the XML declaration and keeps
 * its encoding; the Windows.Data.Xml.Dom serializer does none of the three. Returns the length
 * to use. */
static UINT trim_document_xml(DOMNodeType type, BSTR str)
{
    UINT len = SysStringLen(str);
    WCHAR *decl_end, *attr, *quote;

    if (type != NODE_DOCUMENT || !len) return len;
    if (len >= 2 && str[len - 2] == '\r' && str[len - 1] == '\n') len -= 2;
    if (len < 6 || wcsncmp(str, L"<?xml ", 6) || !(decl_end = wcsstr(str, L"?>"))) return len;

    if ((attr = wcsstr(str, L" encoding=")) && attr < decl_end && (attr[10] == '"' || attr[10] == '\'') &&
        (quote = wcschr(attr + 11, attr[10])) && quote < decl_end)
    {
        UINT removed = quote + 1 - attr;
        memmove(attr, quote + 1, (str + len - (quote + 1)) * sizeof(WCHAR));
        len -= removed;
        decl_end -= removed;
    }
    if (decl_end + 4 <= str + len && decl_end[2] == '\r' && decl_end[3] == '\n')
    {
        memmove(decl_end + 2, decl_end + 4, (str + len - (decl_end + 4)) * sizeof(WCHAR));
        len -= 2;
    }
    return len;
}

static HRESULT WINAPI xml_node_serializer_GetXml(IXmlNodeSerializer *iface, HSTRING *outer_xml)
{
    struct xml_node *impl = impl_from_IXmlNodeSerializer(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, outer_xml %p.\n", iface, outer_xml);

    *outer_xml = NULL;
    if ((hr = IXMLDOMNode_get_xml(impl->node, &str)) == S_OK)
        hr = WindowsCreateString(str, trim_document_xml(impl->type, str), outer_xml);
    else if (SUCCEEDED(hr))
        hr = S_OK;
    SysFreeString(str);
    return hr;
}

static HRESULT WINAPI xml_node_serializer_get_InnerText(IXmlNodeSerializer *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlNodeSerializer(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNode_get_text(impl->node, &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_node_serializer_put_InnerText(IXmlNodeSerializer *iface, HSTRING value)
{
    struct xml_node *impl = impl_from_IXmlNodeSerializer(iface);
    BSTR str;
    HRESULT hr;

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));

    if (!(str = bstr_from_hstring(value))) return E_OUTOFMEMORY;
    hr = IXMLDOMNode_put_text(impl->node, str);
    SysFreeString(str);
    return hr;
}

static const IXmlNodeSerializerVtbl xml_node_serializer_vtbl =
{
    xml_node_serializer_QueryInterface,
    xml_node_serializer_AddRef,
    xml_node_serializer_Release,
    /* IInspectable methods */
    xml_node_serializer_GetIids,
    xml_node_serializer_GetRuntimeClassName,
    xml_node_serializer_GetTrustLevel,
    /* IXmlNodeSerializer methods */
    xml_node_serializer_GetXml,
    xml_node_serializer_get_InnerText,
    xml_node_serializer_put_InnerText,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_document, IXmlDocument)

static IXMLDOMDocument3 *domdoc(struct xml_node *impl)
{
    return (IXMLDOMDocument3 *)impl->node;
}

static HRESULT WINAPI xml_document_get_Doctype(IXmlDocument *iface, IXmlDocumentType **value)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMDocumentType *doctype = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMDocument3_get_doctype(domdoc(impl), &doctype);
    return wrap_node(hr, (IXMLDOMNode *)doctype, &IID_IXmlDocumentType, (void **)value);
}

static HRESULT WINAPI xml_document_get_Implementation(IXmlDocument *iface, IXmlDomImplementation **value)
{
    FIXME("iface %p, value %p stub!\n", iface, value);
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_document_get_DocumentElement(IXmlDocument *iface, IXmlElement **value)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMElement *element = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMDocument3_get_documentElement(domdoc(impl), &element);
    return wrap_node(hr, (IXMLDOMNode *)element, &IID_IXmlElement, (void **)value);
}

static HRESULT WINAPI xml_document_CreateElement(IXmlDocument *iface, HSTRING tag_name, IXmlElement **new_element)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMElement *element = NULL;
    HRESULT hr;
    BSTR name;

    TRACE("iface %p, tag_name %s, new_element %p.\n", iface, debugstr_hstring(tag_name), new_element);

    *new_element = NULL;
    if (!WindowsGetStringLen(tag_name)) return E_FAIL;
    if (!(name = bstr_from_hstring(tag_name))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createElement(domdoc(impl), name, &element);
    SysFreeString(name);
    return wrap_node(hr, (IXMLDOMNode *)element, &IID_IXmlElement, (void **)new_element);
}

static HRESULT WINAPI xml_document_CreateDocumentFragment(IXmlDocument *iface,
                                                          IXmlDocumentFragment **new_document_fragment)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMDocumentFragment *fragment = NULL;
    HRESULT hr;

    TRACE("iface %p, new_document_fragment %p.\n", iface, new_document_fragment);

    hr = IXMLDOMDocument3_createDocumentFragment(domdoc(impl), &fragment);
    return wrap_node(hr, (IXMLDOMNode *)fragment, &IID_IXmlDocumentFragment, (void **)new_document_fragment);
}

static HRESULT WINAPI xml_document_CreateTextNode(IXmlDocument *iface, HSTRING data, IXmlText **new_text_node)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMText *text = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, data %s, new_text_node %p.\n", iface, debugstr_hstring(data), new_text_node);

    *new_text_node = NULL;
    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createTextNode(domdoc(impl), str, &text);
    SysFreeString(str);
    return wrap_node(hr, (IXMLDOMNode *)text, &IID_IXmlText, (void **)new_text_node);
}

static HRESULT WINAPI xml_document_CreateComment(IXmlDocument *iface, HSTRING data, IXmlComment **new_comment)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMComment *comment = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, data %s, new_comment %p.\n", iface, debugstr_hstring(data), new_comment);

    *new_comment = NULL;
    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createComment(domdoc(impl), str, &comment);
    SysFreeString(str);
    return wrap_node(hr, (IXMLDOMNode *)comment, &IID_IXmlComment, (void **)new_comment);
}

static HRESULT WINAPI xml_document_CreateProcessingInstruction(IXmlDocument *iface, HSTRING target, HSTRING data,
                                                               IXmlProcessingInstruction **new_processing_instruction)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMProcessingInstruction *pi = NULL;
    BSTR str_target, str_data;
    HRESULT hr;

    TRACE("iface %p, target %s, data %s, new_processing_instruction %p.\n", iface, debugstr_hstring(target),
          debugstr_hstring(data), new_processing_instruction);

    *new_processing_instruction = NULL;
    str_target = bstr_from_hstring(target);
    str_data = bstr_from_hstring(data);
    if (str_target && str_data)
        hr = IXMLDOMDocument3_createProcessingInstruction(domdoc(impl), str_target, str_data, &pi);
    else
        hr = E_OUTOFMEMORY;
    SysFreeString(str_target);
    SysFreeString(str_data);
    return wrap_node(hr, (IXMLDOMNode *)pi, &IID_IXmlProcessingInstruction, (void **)new_processing_instruction);
}

static HRESULT WINAPI xml_document_CreateAttribute(IXmlDocument *iface, HSTRING name, IXmlAttribute **new_attribute)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMAttribute *attr = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, name %s, new_attribute %p.\n", iface, debugstr_hstring(name), new_attribute);

    *new_attribute = NULL;
    if (!WindowsGetStringLen(name)) return E_FAIL;
    if (!(str = bstr_from_hstring(name))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createAttribute(domdoc(impl), str, &attr);
    SysFreeString(str);
    return wrap_node(hr, (IXMLDOMNode *)attr, &IID_IXmlAttribute, (void **)new_attribute);
}

static HRESULT WINAPI xml_document_CreateEntityReference(IXmlDocument *iface, HSTRING name,
                                                         IXmlEntityReference **new_entity_reference)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMEntityReference *entref = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, name %s, new_entity_reference %p.\n", iface, debugstr_hstring(name), new_entity_reference);

    *new_entity_reference = NULL;
    if (!WindowsGetStringLen(name)) return E_FAIL;
    if (!(str = bstr_from_hstring(name))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createEntityReference(domdoc(impl), str, &entref);
    SysFreeString(str);
    return wrap_node(hr, (IXMLDOMNode *)entref, &IID_IXmlEntityReference, (void **)new_entity_reference);
}

static HRESULT WINAPI xml_document_GetElementsByTagName(IXmlDocument *iface, HSTRING tag_name, IXmlNodeList **elements)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMNodeList *list = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, tag_name %s, elements %p.\n", iface, debugstr_hstring(tag_name), elements);

    *elements = NULL;
    if (!(str = bstr_from_hstring(tag_name))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_getElementsByTagName(domdoc(impl), str, &list);
    SysFreeString(str);
    return wrap_node_list(hr, list, elements);
}

static HRESULT WINAPI xml_document_CreateCDataSection(IXmlDocument *iface, HSTRING data,
                                                      IXmlCDataSection **new_cdata_section)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMCDATASection *cdata = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, data %s, new_cdata_section %p.\n", iface, debugstr_hstring(data), new_cdata_section);

    *new_cdata_section = NULL;
    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_createCDATASection(domdoc(impl), str, &cdata);
    SysFreeString(str);
    return wrap_node(hr, (IXMLDOMNode *)cdata, &IID_IXmlCDataSection, (void **)new_cdata_section);
}

static HRESULT WINAPI xml_document_get_DocumentUri(IXmlDocument *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMDocument3_get_url(domdoc(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT create_node_ns(struct xml_node *impl, DOMNodeType type, IInspectable *namespace_uri,
                              HSTRING qualified_name, REFIID iid, void **out)
{
    IXMLDOMNode *node = NULL;
    BSTR name, ns;
    VARIANT var;
    HRESULT hr;

    *out = NULL;
    if (!WindowsGetStringLen(qualified_name)) return E_INVALIDARG;
    if (FAILED(hr = bstr_from_inspectable(namespace_uri, &ns))) return hr;
    if (!(name = bstr_from_hstring(qualified_name)))
    {
        SysFreeString(ns);
        return E_OUTOFMEMORY;
    }
    V_VT(&var) = VT_I4;
    V_I4(&var) = type;
    hr = IXMLDOMDocument3_createNode(domdoc(impl), var, name, ns, &node);
    SysFreeString(name);
    SysFreeString(ns);
    return wrap_node(hr, node, iid, out);
}

static HRESULT WINAPI xml_document_CreateAttributeNS(IXmlDocument *iface, IInspectable *namespace_uri,
                                                     HSTRING qualified_name, IXmlAttribute **new_attribute)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);

    TRACE("iface %p, namespace_uri %p, qualified_name %s, new_attribute %p.\n", iface, namespace_uri,
          debugstr_hstring(qualified_name), new_attribute);

    return create_node_ns(impl, NODE_ATTRIBUTE, namespace_uri, qualified_name, &IID_IXmlAttribute,
                          (void **)new_attribute);
}

static HRESULT WINAPI xml_document_CreateElementNS(IXmlDocument *iface, IInspectable *namespace_uri,
                                                   HSTRING qualified_name, IXmlElement **new_element)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);

    TRACE("iface %p, namespace_uri %p, qualified_name %s, new_element %p.\n", iface, namespace_uri,
          debugstr_hstring(qualified_name), new_element);

    return create_node_ns(impl, NODE_ELEMENT, namespace_uri, qualified_name, &IID_IXmlElement,
                          (void **)new_element);
}

static HRESULT WINAPI xml_document_GetElementById(IXmlDocument *iface, HSTRING element_id, IXmlElement **element)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMNode *node = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, element_id %s, element %p.\n", iface, debugstr_hstring(element_id), element);

    *element = NULL;
    if (!(str = bstr_from_hstring(element_id))) return E_OUTOFMEMORY;
    hr = IXMLDOMDocument3_nodeFromID(domdoc(impl), str, &node);
    SysFreeString(str);
    return wrap_node(hr, node, &IID_IXmlElement, (void **)element);
}

static HRESULT WINAPI xml_document_ImportNode(IXmlDocument *iface, IXmlNode *node, boolean deep, IXmlNode **new_node)
{
    struct xml_node *impl = impl_from_IXmlDocument(iface);
    IXMLDOMNode *source = unsafe_domnode_from_inspectable(node), *clone = NULL;
    HRESULT hr;

    TRACE("iface %p, node %p, deep %d, new_node %p.\n", iface, node, deep, new_node);

    *new_node = NULL;
    if (!source) return E_INVALIDARG;
    hr = IXMLDOMDocument3_importNode(domdoc(impl), source, deep ? VARIANT_TRUE : VARIANT_FALSE, &clone);
    return wrap_node(hr, clone, &IID_IXmlNode, (void **)new_node);
}

static const IXmlDocumentVtbl xml_document_vtbl =
{
    xml_document_QueryInterface,
    xml_document_AddRef,
    xml_document_Release,
    /* IInspectable methods */
    xml_document_GetIids,
    xml_document_GetRuntimeClassName,
    xml_document_GetTrustLevel,
    /* IXmlDocument methods */
    xml_document_get_Doctype,
    xml_document_get_Implementation,
    xml_document_get_DocumentElement,
    xml_document_CreateElement,
    xml_document_CreateDocumentFragment,
    xml_document_CreateTextNode,
    xml_document_CreateComment,
    xml_document_CreateProcessingInstruction,
    xml_document_CreateAttribute,
    xml_document_CreateEntityReference,
    xml_document_GetElementsByTagName,
    xml_document_CreateCDataSection,
    xml_document_get_DocumentUri,
    xml_document_CreateAttributeNS,
    xml_document_CreateElementNS,
    xml_document_GetElementById,
    xml_document_ImportNode,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_document_io, IXmlDocumentIO)

/* The MSXML parse error codes Windows.Data.Xml.Dom returns, for the libxml2 errors that
 * correspond to them. */
static HRESULT parse_error_from_libxml(void)
{
    const xmlError *error = xmlGetLastError();

    if (!error) return E_FAIL;
    switch (error->code)
    {
    case XML_ERR_DOCUMENT_EMPTY: return XML_E_MISSINGROOT;
    case XML_ERR_DOCUMENT_END: return XML_E_MULTIPLEROOTS;
    case XML_ERR_TAG_NOT_FINISHED: return XML_E_UNCLOSEDTAG;
    case XML_ERR_TAG_NAME_MISMATCH: return XML_E_ENDTAGMISMATCH;
    case XML_ERR_ATTRIBUTE_REDEFINED: return XML_E_DUPLICATEATTRIBUTE;
    default:
        WARN("libxml2 error %d (%s).\n", error->code, debugstr_a(error->message));
        return E_FAIL;
    }
}

/* The parse error of a failed load: msxml3 reports an MSXML code when its own parser ran,
 * otherwise the error libxml2 recorded is mapped. */
static HRESULT load_error(struct xml_node *impl)
{
    IXMLDOMParseError *error;
    LONG code = 0;

    if (SUCCEEDED(IXMLDOMDocument3_get_parseError(domdoc(impl), &error)))
    {
        IXMLDOMParseError_get_errorCode(error, &code);
        IXMLDOMParseError_Release(error);
        if (((ULONG)code & 0xfffff000) == 0xc00ce000) return code;
    }
    return parse_error_from_libxml();
}

static HRESULT WINAPI xml_document_io_LoadXml(IXmlDocumentIO *iface, HSTRING xml)
{
    struct xml_node *impl = impl_from_IXmlDocumentIO(iface);
    VARIANT_BOOL success = VARIANT_FALSE;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, xml %s.\n", iface, debugstr_hstring(xml));

    if (!WindowsGetStringLen(xml)) hr = XML_E_MISSINGROOT;
    else if (!(str = bstr_from_hstring(xml))) return E_OUTOFMEMORY;
    else
    {
        xmlResetLastError();
        hr = IXMLDOMDocument3_loadXML(domdoc(impl), str, &success);
        SysFreeString(str);
        if (FAILED(hr)) return hr;
        if (success == VARIANT_TRUE) return S_OK;
        hr = load_error(impl);
    }

    /* A failed load leaves the document empty, as on Windows; loading nothing does that. */
    IXMLDOMDocument3_loadXML(domdoc(impl), NULL, &success);
    return hr;
}

static HRESULT WINAPI xml_document_io_LoadXmlWithSettings(IXmlDocumentIO *iface, HSTRING xml,
                                                          IXmlLoadSettings *load_settings)
{
    FIXME("iface %p, xml %s, load_settings %p: settings ignored.\n", iface, debugstr_hstring(xml), load_settings);
    return xml_document_io_LoadXml(iface, xml);
}

static HRESULT WINAPI xml_document_io_SaveToFileAsync(IXmlDocumentIO *iface, IStorageFile *file,
                                                      IAsyncAction **async_info)
{
    FIXME("iface %p, file %p, async_info %p stub!\n", iface, file, async_info);
    *async_info = NULL;
    return E_NOTIMPL;
}

static const IXmlDocumentIOVtbl xml_document_io_vtbl =
{
    xml_document_io_QueryInterface,
    xml_document_io_AddRef,
    xml_document_io_Release,
    /* IInspectable methods */
    xml_document_io_GetIids,
    xml_document_io_GetRuntimeClassName,
    xml_document_io_GetTrustLevel,
    /* IXmlDocumentIO methods */
    xml_document_io_LoadXml,
    xml_document_io_LoadXmlWithSettings,
    xml_document_io_SaveToFileAsync,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_document_io2, IXmlDocumentIO2)

static HRESULT WINAPI xml_document_io2_LoadXmlFromBuffer(IXmlDocumentIO2 *iface, IBuffer *buffer)
{
    FIXME("iface %p, buffer %p stub!\n", iface, buffer);
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_document_io2_LoadXmlFromBufferWithSettings(IXmlDocumentIO2 *iface, IBuffer *buffer,
                                                                     IXmlLoadSettings *load_settings)
{
    FIXME("iface %p, buffer %p, load_settings %p stub!\n", iface, buffer, load_settings);
    return E_NOTIMPL;
}

static const IXmlDocumentIO2Vtbl xml_document_io2_vtbl =
{
    xml_document_io2_QueryInterface,
    xml_document_io2_AddRef,
    xml_document_io2_Release,
    /* IInspectable methods */
    xml_document_io2_GetIids,
    xml_document_io2_GetRuntimeClassName,
    xml_document_io2_GetTrustLevel,
    /* IXmlDocumentIO2 methods */
    xml_document_io2_LoadXmlFromBuffer,
    xml_document_io2_LoadXmlFromBufferWithSettings,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_element, IXmlElement)

static IXMLDOMElement *domelement(struct xml_node *impl)
{
    return (IXMLDOMElement *)impl->node;
}

static HRESULT WINAPI xml_element_get_TagName(IXmlElement *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMElement_get_tagName(domelement(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_element_GetAttribute(IXmlElement *iface, HSTRING attribute_name, HSTRING *attribute_value)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    VARIANT var;
    HRESULT hr;
    BSTR name;

    TRACE("iface %p, attribute_name %s, attribute_value %p.\n", iface, debugstr_hstring(attribute_name),
          attribute_value);

    *attribute_value = NULL;
    if (!(name = bstr_from_hstring(attribute_name))) return E_OUTOFMEMORY;
    VariantInit(&var);
    hr = IXMLDOMElement_getAttribute(domelement(impl), name, &var);
    SysFreeString(name);
    if (hr == S_OK && V_VT(&var) == VT_BSTR) hr = hstring_from_bstr(V_BSTR(&var), attribute_value);
    else if (SUCCEEDED(hr)) hr = S_OK;
    VariantClear(&var);
    return hr;
}

static HRESULT WINAPI xml_element_SetAttribute(IXmlElement *iface, HSTRING attribute_name, HSTRING attribute_value)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    VARIANT var;
    HRESULT hr;
    BSTR name;

    TRACE("iface %p, attribute_name %s, attribute_value %s.\n", iface, debugstr_hstring(attribute_name),
          debugstr_hstring(attribute_value));

    if (!(name = bstr_from_hstring(attribute_name))) return E_OUTOFMEMORY;
    V_VT(&var) = VT_BSTR;
    if (!(V_BSTR(&var) = bstr_from_hstring(attribute_value)))
    {
        SysFreeString(name);
        return E_OUTOFMEMORY;
    }
    hr = IXMLDOMElement_setAttribute(domelement(impl), name, var);
    SysFreeString(name);
    VariantClear(&var);
    return hr;
}

static HRESULT WINAPI xml_element_RemoveAttribute(IXmlElement *iface, HSTRING attribute_name)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    HRESULT hr;
    BSTR name;

    TRACE("iface %p, attribute_name %s.\n", iface, debugstr_hstring(attribute_name));

    if (!(name = bstr_from_hstring(attribute_name))) return E_OUTOFMEMORY;
    hr = IXMLDOMElement_removeAttribute(domelement(impl), name);
    SysFreeString(name);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_element_GetAttributeNode(IXmlElement *iface, HSTRING attribute_name,
                                                   IXmlAttribute **attribute_node)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    IXMLDOMAttribute *attr = NULL;
    HRESULT hr;
    BSTR name;

    TRACE("iface %p, attribute_name %s, attribute_node %p.\n", iface, debugstr_hstring(attribute_name),
          attribute_node);

    *attribute_node = NULL;
    if (!(name = bstr_from_hstring(attribute_name))) return E_OUTOFMEMORY;
    hr = IXMLDOMElement_getAttributeNode(domelement(impl), name, &attr);
    SysFreeString(name);
    return wrap_node(hr, (IXMLDOMNode *)attr, &IID_IXmlAttribute, (void **)attribute_node);
}

static HRESULT WINAPI xml_element_SetAttributeNode(IXmlElement *iface, IXmlAttribute *new_attribute,
                                                   IXmlAttribute **previous_attribute)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    IXMLDOMNode *node = unsafe_domnode_from_inspectable(new_attribute);
    IXMLDOMAttribute *previous = NULL;
    HRESULT hr;

    TRACE("iface %p, new_attribute %p, previous_attribute %p.\n", iface, new_attribute, previous_attribute);

    *previous_attribute = NULL;
    if (!node) return E_INVALIDARG;
    hr = IXMLDOMElement_setAttributeNode(domelement(impl), (IXMLDOMAttribute *)node, &previous);
    return wrap_node(hr, (IXMLDOMNode *)previous, &IID_IXmlAttribute, (void **)previous_attribute);
}

static HRESULT WINAPI xml_element_RemoveAttributeNode(IXmlElement *iface, IXmlAttribute *attribute_node,
                                                      IXmlAttribute **removed_attribute)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    IXMLDOMNode *node = unsafe_domnode_from_inspectable(attribute_node);
    IXMLDOMAttribute *removed = NULL;
    HRESULT hr;

    TRACE("iface %p, attribute_node %p, removed_attribute %p.\n", iface, attribute_node, removed_attribute);

    *removed_attribute = NULL;
    if (!node) return E_INVALIDARG;
    hr = IXMLDOMElement_removeAttributeNode(domelement(impl), (IXMLDOMAttribute *)node, &removed);
    return wrap_node(hr, (IXMLDOMNode *)removed, &IID_IXmlAttribute, (void **)removed_attribute);
}

static HRESULT WINAPI xml_element_GetElementsByTagName(IXmlElement *iface, HSTRING tag_name, IXmlNodeList **elements)
{
    struct xml_node *impl = impl_from_IXmlElement(iface);
    IXMLDOMNodeList *list = NULL;
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, tag_name %s, elements %p.\n", iface, debugstr_hstring(tag_name), elements);

    *elements = NULL;
    if (!(str = bstr_from_hstring(tag_name))) return E_OUTOFMEMORY;
    hr = IXMLDOMElement_getElementsByTagName(domelement(impl), str, &list);
    SysFreeString(str);
    return wrap_node_list(hr, list, elements);
}

static HRESULT WINAPI xml_element_SetAttributeNS(IXmlElement *iface, IInspectable *namespace_uri,
                                                 HSTRING qualified_name, HSTRING value)
{
    FIXME("iface %p, namespace_uri %p, qualified_name %s, value %s stub!\n", iface, namespace_uri,
          debugstr_hstring(qualified_name), debugstr_hstring(value));
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_element_GetAttributeNS(IXmlElement *iface, IInspectable *namespace_uri,
                                                 HSTRING local_name, HSTRING *value)
{
    FIXME("iface %p, namespace_uri %p, local_name %s, value %p stub!\n", iface, namespace_uri,
          debugstr_hstring(local_name), value);
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_element_RemoveAttributeNS(IXmlElement *iface, IInspectable *namespace_uri,
                                                    HSTRING local_name)
{
    FIXME("iface %p, namespace_uri %p, local_name %s stub!\n", iface, namespace_uri, debugstr_hstring(local_name));
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_element_SetAttributeNodeNS(IXmlElement *iface, IXmlAttribute *new_attribute,
                                                     IXmlAttribute **previous_attribute)
{
    FIXME("iface %p, new_attribute %p, previous_attribute %p stub!\n", iface, new_attribute, previous_attribute);
    *previous_attribute = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_element_GetAttributeNodeNS(IXmlElement *iface, IInspectable *namespace_uri,
                                                     HSTRING local_name, IXmlAttribute **previous_attribute)
{
    FIXME("iface %p, namespace_uri %p, local_name %s, previous_attribute %p stub!\n", iface, namespace_uri,
          debugstr_hstring(local_name), previous_attribute);
    *previous_attribute = NULL;
    return E_NOTIMPL;
}

static const IXmlElementVtbl xml_element_vtbl =
{
    xml_element_QueryInterface,
    xml_element_AddRef,
    xml_element_Release,
    /* IInspectable methods */
    xml_element_GetIids,
    xml_element_GetRuntimeClassName,
    xml_element_GetTrustLevel,
    /* IXmlElement methods */
    xml_element_get_TagName,
    xml_element_GetAttribute,
    xml_element_SetAttribute,
    xml_element_RemoveAttribute,
    xml_element_GetAttributeNode,
    xml_element_SetAttributeNode,
    xml_element_RemoveAttributeNode,
    xml_element_GetElementsByTagName,
    xml_element_SetAttributeNS,
    xml_element_GetAttributeNS,
    xml_element_RemoveAttributeNS,
    xml_element_SetAttributeNodeNS,
    xml_element_GetAttributeNodeNS,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_attribute, IXmlAttribute)

static IXMLDOMAttribute *domattribute(struct xml_node *impl)
{
    return (IXMLDOMAttribute *)impl->node;
}

static HRESULT WINAPI xml_attribute_get_Name(IXmlAttribute *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlAttribute(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMAttribute_get_name(domattribute(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_attribute_get_Specified(IXmlAttribute *iface, boolean *value)
{
    struct xml_node *impl = impl_from_IXmlAttribute(iface);
    VARIANT_BOOL ret = VARIANT_FALSE;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMAttribute_get_specified(domattribute(impl), &ret);
    *value = ret == VARIANT_TRUE;
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_attribute_get_Value(IXmlAttribute *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlAttribute(iface);
    VARIANT var;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    *value = NULL;
    VariantInit(&var);
    hr = IXMLDOMAttribute_get_value(domattribute(impl), &var);
    if (hr == S_OK && V_VT(&var) == VT_BSTR) hr = hstring_from_bstr(V_BSTR(&var), value);
    else if (SUCCEEDED(hr)) hr = S_OK;
    VariantClear(&var);
    return hr;
}

static HRESULT WINAPI xml_attribute_put_Value(IXmlAttribute *iface, HSTRING value)
{
    struct xml_node *impl = impl_from_IXmlAttribute(iface);
    VARIANT var;
    HRESULT hr;

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));

    V_VT(&var) = VT_BSTR;
    if (!(V_BSTR(&var) = bstr_from_hstring(value))) return E_OUTOFMEMORY;
    hr = IXMLDOMAttribute_put_value(domattribute(impl), var);
    VariantClear(&var);
    return hr;
}

static const IXmlAttributeVtbl xml_attribute_vtbl =
{
    xml_attribute_QueryInterface,
    xml_attribute_AddRef,
    xml_attribute_Release,
    /* IInspectable methods */
    xml_attribute_GetIids,
    xml_attribute_GetRuntimeClassName,
    xml_attribute_GetTrustLevel,
    /* IXmlAttribute methods */
    xml_attribute_get_Name,
    xml_attribute_get_Specified,
    xml_attribute_get_Value,
    xml_attribute_put_Value,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_character_data, IXmlCharacterData)

static IXMLDOMCharacterData *domchardata(struct xml_node *impl)
{
    return (IXMLDOMCharacterData *)impl->node;
}

static HRESULT WINAPI xml_character_data_get_Data(IXmlCharacterData *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMCharacterData_get_data(domchardata(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_character_data_put_Data(IXmlCharacterData *iface, HSTRING value)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));

    if (!(str = bstr_from_hstring(value))) return E_OUTOFMEMORY;
    hr = IXMLDOMCharacterData_put_data(domchardata(impl), str);
    SysFreeString(str);
    return hr;
}

static HRESULT WINAPI xml_character_data_get_Length(IXmlCharacterData *iface, UINT32 *value)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    LONG length = 0;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMCharacterData_get_length(domchardata(impl), &length);
    *value = length;
    return hr;
}

static HRESULT WINAPI xml_character_data_SubstringData(IXmlCharacterData *iface, UINT32 offset, UINT32 count,
                                                       HSTRING *data)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, offset %u, count %u, data %p.\n", iface, offset, count, data);

    hr = IXMLDOMCharacterData_substringData(domchardata(impl), offset, count, &str);
    return bstr_to_hstring(hr, str, data);
}

static HRESULT WINAPI xml_character_data_AppendData(IXmlCharacterData *iface, HSTRING data)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, data %s.\n", iface, debugstr_hstring(data));

    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMCharacterData_appendData(domchardata(impl), str);
    SysFreeString(str);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_character_data_InsertData(IXmlCharacterData *iface, UINT32 offset, HSTRING data)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, offset %u, data %s.\n", iface, offset, debugstr_hstring(data));

    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMCharacterData_insertData(domchardata(impl), offset, str);
    SysFreeString(str);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_character_data_DeleteData(IXmlCharacterData *iface, UINT32 offset, UINT32 count)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    HRESULT hr;

    TRACE("iface %p, offset %u, count %u.\n", iface, offset, count);

    hr = IXMLDOMCharacterData_deleteData(domchardata(impl), offset, count);
    return FAILED(hr) ? hr : S_OK;
}

static HRESULT WINAPI xml_character_data_ReplaceData(IXmlCharacterData *iface, UINT32 offset, UINT32 count,
                                                     HSTRING data)
{
    struct xml_node *impl = impl_from_IXmlCharacterData(iface);
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, offset %u, count %u, data %s.\n", iface, offset, count, debugstr_hstring(data));

    if (!(str = bstr_from_hstring(data))) return E_OUTOFMEMORY;
    hr = IXMLDOMCharacterData_replaceData(domchardata(impl), offset, count, str);
    SysFreeString(str);
    return FAILED(hr) ? hr : S_OK;
}

static const IXmlCharacterDataVtbl xml_character_data_vtbl =
{
    xml_character_data_QueryInterface,
    xml_character_data_AddRef,
    xml_character_data_Release,
    /* IInspectable methods */
    xml_character_data_GetIids,
    xml_character_data_GetRuntimeClassName,
    xml_character_data_GetTrustLevel,
    /* IXmlCharacterData methods */
    xml_character_data_get_Data,
    xml_character_data_put_Data,
    xml_character_data_get_Length,
    xml_character_data_SubstringData,
    xml_character_data_AppendData,
    xml_character_data_InsertData,
    xml_character_data_DeleteData,
    xml_character_data_ReplaceData,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_text, IXmlText)

static HRESULT WINAPI xml_text_SplitText(IXmlText *iface, UINT32 offset, IXmlText **second_part)
{
    struct xml_node *impl = impl_from_IXmlText(iface);
    IXMLDOMText *text = NULL;
    HRESULT hr;

    TRACE("iface %p, offset %u, second_part %p.\n", iface, offset, second_part);

    hr = IXMLDOMText_splitText((IXMLDOMText *)impl->node, offset, &text);
    return wrap_node(hr, (IXMLDOMNode *)text, &IID_IXmlText, (void **)second_part);
}

static const IXmlTextVtbl xml_text_vtbl =
{
    xml_text_QueryInterface,
    xml_text_AddRef,
    xml_text_Release,
    /* IInspectable methods */
    xml_text_GetIids,
    xml_text_GetRuntimeClassName,
    xml_text_GetTrustLevel,
    /* IXmlText methods */
    xml_text_SplitText,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_processing_instruction, IXmlProcessingInstruction)

static IXMLDOMProcessingInstruction *dompi(struct xml_node *impl)
{
    return (IXMLDOMProcessingInstruction *)impl->node;
}

static HRESULT WINAPI xml_processing_instruction_get_Target(IXmlProcessingInstruction *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlProcessingInstruction(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMProcessingInstruction_get_target(dompi(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_processing_instruction_get_Data(IXmlProcessingInstruction *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlProcessingInstruction(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMProcessingInstruction_get_data(dompi(impl), &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_processing_instruction_put_Data(IXmlProcessingInstruction *iface, HSTRING value)
{
    struct xml_node *impl = impl_from_IXmlProcessingInstruction(iface);
    HRESULT hr;
    BSTR str;

    TRACE("iface %p, value %s.\n", iface, debugstr_hstring(value));

    if (!(str = bstr_from_hstring(value))) return E_OUTOFMEMORY;
    hr = IXMLDOMProcessingInstruction_put_data(dompi(impl), str);
    SysFreeString(str);
    return hr;
}

static const IXmlProcessingInstructionVtbl xml_processing_instruction_vtbl =
{
    xml_processing_instruction_QueryInterface,
    xml_processing_instruction_AddRef,
    xml_processing_instruction_Release,
    /* IInspectable methods */
    xml_processing_instruction_GetIids,
    xml_processing_instruction_GetRuntimeClassName,
    xml_processing_instruction_GetTrustLevel,
    /* IXmlProcessingInstruction methods */
    xml_processing_instruction_get_Target,
    xml_processing_instruction_get_Data,
    xml_processing_instruction_put_Data,
};

DEFINE_XML_NODE_IINSPECTABLE(xml_document_type, IXmlDocumentType)

static HRESULT WINAPI xml_document_type_get_Name(IXmlDocumentType *iface, HSTRING *value)
{
    struct xml_node *impl = impl_from_IXmlDocumentType(iface);
    BSTR str = NULL;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMDocumentType_get_name((IXMLDOMDocumentType *)impl->node, &str);
    return bstr_to_hstring(hr, str, value);
}

static HRESULT WINAPI xml_document_type_get_Entities(IXmlDocumentType *iface, IXmlNamedNodeMap **value)
{
    FIXME("iface %p, value %p stub!\n", iface, value);
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_document_type_get_Notations(IXmlDocumentType *iface, IXmlNamedNodeMap **value)
{
    FIXME("iface %p, value %p stub!\n", iface, value);
    *value = NULL;
    return E_NOTIMPL;
}

static const IXmlDocumentTypeVtbl xml_document_type_vtbl =
{
    xml_document_type_QueryInterface,
    xml_document_type_AddRef,
    xml_document_type_Release,
    /* IInspectable methods */
    xml_document_type_GetIids,
    xml_document_type_GetRuntimeClassName,
    xml_document_type_GetTrustLevel,
    /* IXmlDocumentType methods */
    xml_document_type_get_Name,
    xml_document_type_get_Entities,
    xml_document_type_get_Notations,
};

static HRESULT xml_node_create(IXMLDOMNode *node, REFIID iid, void **out)
{
    struct xml_node *impl;
    HRESULT hr;

    if (!(impl = calloc(1, sizeof(*impl)))) return E_OUTOFMEMORY;
    impl->IXmlNode_iface.lpVtbl = &xml_node_vtbl;
    impl->IXmlNodeSelector_iface.lpVtbl = &xml_node_selector_vtbl;
    impl->IXmlNodeSerializer_iface.lpVtbl = &xml_node_serializer_vtbl;
    impl->IXmlDocument_iface.lpVtbl = &xml_document_vtbl;
    impl->IXmlDocumentIO_iface.lpVtbl = &xml_document_io_vtbl;
    impl->IXmlDocumentIO2_iface.lpVtbl = &xml_document_io2_vtbl;
    impl->IXmlElement_iface.lpVtbl = &xml_element_vtbl;
    impl->IXmlAttribute_iface.lpVtbl = &xml_attribute_vtbl;
    impl->IXmlCharacterData_iface.lpVtbl = &xml_character_data_vtbl;
    impl->IXmlText_iface.lpVtbl = &xml_text_vtbl;
    impl->IXmlProcessingInstruction_iface.lpVtbl = &xml_processing_instruction_vtbl;
    impl->IXmlDocumentType_iface.lpVtbl = &xml_document_type_vtbl;
    impl->ref = 1;
    if (FAILED(hr = IXMLDOMNode_get_nodeType(node, &impl->type)) ||
        FAILED(hr = IXMLDOMNode_QueryInterface(node, &IID_IXMLDOMNode, (void **)&impl->node)))
    {
        free(impl);
        return hr;
    }

    hr = xml_node_QueryInterface(&impl->IXmlNode_iface, iid, out);
    xml_node_Release(&impl->IXmlNode_iface);
    return hr;
}

static inline struct xml_node_list *impl_from_IXmlNodeList(IXmlNodeList *iface)
{
    return CONTAINING_RECORD(iface, struct xml_node_list, IXmlNodeList_iface);
}

static HRESULT WINAPI xml_node_list_QueryInterface(IXmlNodeList *iface, REFIID iid, void **out)
{
    struct xml_node_list *impl = impl_from_IXmlNodeList(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IXmlNodeList))
    {
        IXmlNodeList_AddRef((*out = &impl->IXmlNodeList_iface));
        return S_OK;
    }

    FIXME("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI xml_node_list_AddRef(IXmlNodeList *iface)
{
    struct xml_node_list *impl = impl_from_IXmlNodeList(iface);
    ULONG ref = InterlockedIncrement(&impl->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI xml_node_list_Release(IXmlNodeList *iface)
{
    struct xml_node_list *impl = impl_from_IXmlNodeList(iface);
    ULONG ref = InterlockedDecrement(&impl->ref);

    TRACE("iface %p, ref %lu.\n", iface, ref);

    if (!ref)
    {
        IXMLDOMNodeList_Release(impl->list);
        free(impl);
    }
    return ref;
}

static HRESULT WINAPI xml_node_list_GetIids(IXmlNodeList *iface, ULONG *iid_count, IID **iids)
{
    FIXME("iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids);
    return E_NOTIMPL;
}

static HRESULT WINAPI xml_node_list_GetRuntimeClassName(IXmlNodeList *iface, HSTRING *class_name)
{
    const WCHAR *name = RuntimeClass_Windows_Data_Xml_Dom_XmlNodeList;
    TRACE("iface %p, class_name %p.\n", iface, class_name);
    return WindowsCreateString(name, wcslen(name), class_name);
}

static HRESULT WINAPI xml_node_list_GetTrustLevel(IXmlNodeList *iface, TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI xml_node_list_get_Length(IXmlNodeList *iface, UINT32 *value)
{
    struct xml_node_list *impl = impl_from_IXmlNodeList(iface);
    LONG length = 0;
    HRESULT hr;

    TRACE("iface %p, value %p.\n", iface, value);

    hr = IXMLDOMNodeList_get_length(impl->list, &length);
    *value = length;
    return hr;
}

static HRESULT WINAPI xml_node_list_Item(IXmlNodeList *iface, UINT32 index, IXmlNode **node)
{
    struct xml_node_list *impl = impl_from_IXmlNodeList(iface);
    IXMLDOMNode *item = NULL;
    HRESULT hr;

    TRACE("iface %p, index %u, node %p.\n", iface, index, node);

    if (index > MAXLONG)
    {
        *node = NULL;
        return S_OK;
    }
    hr = IXMLDOMNodeList_get_item(impl->list, index, &item);
    return wrap_node(hr, item, &IID_IXmlNode, (void **)node);
}

static const IXmlNodeListVtbl xml_node_list_vtbl =
{
    xml_node_list_QueryInterface,
    xml_node_list_AddRef,
    xml_node_list_Release,
    /* IInspectable methods */
    xml_node_list_GetIids,
    xml_node_list_GetRuntimeClassName,
    xml_node_list_GetTrustLevel,
    /* IXmlNodeList methods */
    xml_node_list_get_Length,
    xml_node_list_Item,
};

struct xml_document_factory
{
    IActivationFactory IActivationFactory_iface;
    IXmlDocumentStatics IXmlDocumentStatics_iface;
};

static inline struct xml_document_factory *impl_from_IActivationFactory(IActivationFactory *iface)
{
    return CONTAINING_RECORD(iface, struct xml_document_factory, IActivationFactory_iface);
}

static HRESULT WINAPI factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    struct xml_document_factory *impl = impl_from_IActivationFactory(iface);

    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID(iid, &IID_IXmlDocumentStatics))
        *out = &impl->IXmlDocumentStatics_iface;
    else
    {
        FIXME("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI factory_AddRef(IActivationFactory *iface)
{
    return 2;
}

static ULONG WINAPI factory_Release(IActivationFactory *iface)
{
    return 1;
}

static HRESULT WINAPI factory_GetIids(IActivationFactory *iface, ULONG *iid_count, IID **iids)
{
    FIXME("iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids);
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *class_name)
{
    FIXME("iface %p, class_name %p stub!\n", iface, class_name);
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *trust_level)
{
    TRACE("iface %p, trust_level %p.\n", iface, trust_level);
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    IXMLDOMDocument3 *doc;
    HRESULT hr;

    TRACE("iface %p, instance %p.\n", iface, instance);

    *instance = NULL;
    if (FAILED(hr = dom_document_create(MSXML6, (void **)&doc))) return hr;
    /* Windows.Data.Xml.Dom keeps the white space between elements. */
    if (SUCCEEDED(hr = IXMLDOMDocument3_put_preserveWhiteSpace(doc, VARIANT_TRUE)))
        hr = xml_node_create((IXMLDOMNode *)doc, &IID_IXmlDocument, (void **)instance);
    IXMLDOMDocument3_Release(doc);
    return hr;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

static inline struct xml_document_factory *impl_from_IXmlDocumentStatics(IXmlDocumentStatics *iface)
{
    return CONTAINING_RECORD(iface, struct xml_document_factory, IXmlDocumentStatics_iface);
}

static HRESULT WINAPI statics_QueryInterface(IXmlDocumentStatics *iface, REFIID iid, void **out)
{
    return factory_QueryInterface(&impl_from_IXmlDocumentStatics(iface)->IActivationFactory_iface, iid, out);
}

static ULONG WINAPI statics_AddRef(IXmlDocumentStatics *iface)
{
    return 2;
}

static ULONG WINAPI statics_Release(IXmlDocumentStatics *iface)
{
    return 1;
}

static HRESULT WINAPI statics_GetIids(IXmlDocumentStatics *iface, ULONG *iid_count, IID **iids)
{
    return factory_GetIids(&impl_from_IXmlDocumentStatics(iface)->IActivationFactory_iface, iid_count, iids);
}

static HRESULT WINAPI statics_GetRuntimeClassName(IXmlDocumentStatics *iface, HSTRING *class_name)
{
    return factory_GetRuntimeClassName(&impl_from_IXmlDocumentStatics(iface)->IActivationFactory_iface, class_name);
}

static HRESULT WINAPI statics_GetTrustLevel(IXmlDocumentStatics *iface, TrustLevel *trust_level)
{
    return factory_GetTrustLevel(&impl_from_IXmlDocumentStatics(iface)->IActivationFactory_iface, trust_level);
}

static HRESULT WINAPI statics_LoadFromUriAsync(IXmlDocumentStatics *iface, IUriRuntimeClass *uri,
                                               IAsyncOperation_XmlDocument **async_operation)
{
    FIXME("iface %p, uri %p, async_operation %p stub!\n", iface, uri, async_operation);
    *async_operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromUriWithSettingsAsync(IXmlDocumentStatics *iface, IUriRuntimeClass *uri,
                                                           IXmlLoadSettings *load_settings,
                                                           IAsyncOperation_XmlDocument **async_operation)
{
    FIXME("iface %p, uri %p, load_settings %p, async_operation %p stub!\n", iface, uri, load_settings,
          async_operation);
    *async_operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromFileAsync(IXmlDocumentStatics *iface, IStorageFile *file,
                                                IAsyncOperation_XmlDocument **async_operation)
{
    FIXME("iface %p, file %p, async_operation %p stub!\n", iface, file, async_operation);
    *async_operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_LoadFromFileWithSettingsAsync(IXmlDocumentStatics *iface, IStorageFile *file,
                                                            IXmlLoadSettings *load_settings,
                                                            IAsyncOperation_XmlDocument **async_operation)
{
    FIXME("iface %p, file %p, load_settings %p, async_operation %p stub!\n", iface, file, load_settings,
          async_operation);
    *async_operation = NULL;
    return E_NOTIMPL;
}

static const IXmlDocumentStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IXmlDocumentStatics methods */
    statics_LoadFromUriAsync,
    statics_LoadFromUriWithSettingsAsync,
    statics_LoadFromFileAsync,
    statics_LoadFromFileWithSettingsAsync,
};

static struct xml_document_factory xml_document_factory =
{
    {&factory_vtbl},
    {&statics_vtbl},
};

/* msxml6.dll forwards its DllGetActivationFactory here; Windows registers the
 * Windows.Data.Xml.Dom classes with msxml6.dll. */
HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    const WCHAR *name = WindowsGetStringRawBuffer(classid, NULL);

    TRACE("classid %s, factory %p.\n", debugstr_hstring(classid), factory);

    if (!wcscmp(name, RuntimeClass_Windows_Data_Xml_Dom_XmlDocument))
        return IActivationFactory_QueryInterface(&xml_document_factory.IActivationFactory_iface,
                                                 &IID_IActivationFactory, (void **)factory);

    FIXME("class %s not implemented.\n", debugstr_hstring(classid));
    *factory = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}
