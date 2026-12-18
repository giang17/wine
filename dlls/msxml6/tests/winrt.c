/*
 * Tests for Windows.Data.Xml
 *
 * Copyright 2026 Vibhav Pant for CodeWeavers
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

#include <windows.h>
#include <ole2.h>

#include <initguid.h>
#include <roapi.h>
#include <winstring.h>

#define WIDL_using_Windows_Foundation
#include <windows.foundation.h>
#define WIDL_using_Windows_Data_Xml_Dom
#include <windows.data.xml.dom.h>

#include <wine/test.h>

#define check_interface(a, b, c) check_interface_(__LINE__, a, b, c)
static void check_interface_(unsigned int line, void *iface_ptr, REFIID iid, BOOL supported)
{
    IUnknown *iface = iface_ptr;
    HRESULT hr, expected_hr;
    IUnknown *unk;

    expected_hr = supported ? S_OK : E_NOINTERFACE;

    hr = IUnknown_QueryInterface(iface, iid, (void **)&unk);
    ok_(__FILE__, line)(hr == expected_hr, "Got hr %#lx, expected %#lx.\n", hr, expected_hr);
    if (SUCCEEDED(hr))
        IUnknown_Release(unk);
}

static void test_IXmlDocumentStatics(void)
{
    static const WCHAR *doc_class_name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;

    IActivationFactory *factory;
    HSTRING_HEADER hdr;
    IInspectable *doc;
    HSTRING str;
    HRESULT hr;

    WindowsCreateStringReference(doc_class_name, wcslen(doc_class_name), &hdr, &str);
    hr = RoGetActivationFactory(str, &IID_IActivationFactory, (void **)&factory);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping.\n", debugstr_w(doc_class_name));
        return;
    }

    check_interface(factory, &IID_IUnknown, TRUE);
    check_interface(factory, &IID_IInspectable, TRUE);
    check_interface(factory, &IID_IAgileObject, TRUE);
    check_interface(factory, &IID_IXmlDocumentStatics, TRUE);

    hr = IActivationFactory_ActivateInstance(factory, &doc);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    check_interface(doc, &IID_IUnknown, TRUE);
    check_interface(doc, &IID_IAgileObject, TRUE);
    check_interface(doc, &IID_IXmlDocument, TRUE);
    check_interface(doc, &IID_IXmlNode, TRUE);
    check_interface(doc, &IID_IXmlNodeSelector, TRUE);
    check_interface(doc, &IID_IXmlNodeSerializer, TRUE);

    IInspectable_Release(doc);
    IActivationFactory_Release(factory);
}

static void test_CreateAttributeNS(void)
{
    static const WCHAR *doc_class_name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;
    IInspectable *object;
    IXmlAttribute *attr;
    HSTRING_HEADER hdr;
    IXmlDocument *doc;
    HSTRING str;
    HRESULT hr;

    WindowsCreateStringReference(doc_class_name, wcslen(doc_class_name), &hdr, &str);
    hr = RoActivateInstance(str, (IInspectable **)&object);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx\n", hr);
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip("%s runtimeclass not registered, skipping.\n", debugstr_w(doc_class_name));
        return;
    }

    hr = IInspectable_QueryInterface(object, &IID_IXmlDocument, (void **)&doc);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IInspectable_Release(object);

    attr = (void *)0x1;
    hr = IXmlDocument_CreateAttributeNS(doc, NULL, NULL, &attr);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);
    ok(!attr, "Unexpected value %p.\n", attr);

    WindowsCreateStringReference(L"foo", wcslen(L"foo"), &hdr, &str);
    hr = IXmlDocument_CreateAttributeNS(doc, NULL, str, &attr);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_interface(attr, &IID_IUnknown, TRUE);
    check_interface(attr, &IID_IInspectable, TRUE);
    check_interface(attr, &IID_IAgileObject, TRUE);
    check_interface(attr, &IID_IXmlNode, TRUE);
    check_interface(attr, &IID_IXmlNodeSelector, TRUE);
    check_interface(attr, &IID_IXmlNodeSerializer, TRUE);
    IXmlAttribute_Release(attr);

    IXmlDocument_Release(doc);
}

static HSTRING create_hstring(const WCHAR *str)
{
    HSTRING ret;
    HRESULT hr;

    hr = WindowsCreateString(str, wcslen(str), &ret);
    ok(hr == S_OK, "WindowsCreateString failed, hr %#lx.\n", hr);
    return ret;
}

static const WCHAR *hstr(HSTRING str)
{
    return WindowsGetStringRawBuffer(str, NULL);
}

static IXmlDocument *create_document(void)
{
    static const WCHAR *doc_class_name = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;
    IInspectable *object;
    IXmlDocument *doc;
    HSTRING_HEADER hdr;
    HSTRING str;
    HRESULT hr;

    WindowsCreateStringReference(doc_class_name, wcslen(doc_class_name), &hdr, &str);
    hr = RoActivateInstance(str, &object);
    ok(hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr);
    if (FAILED(hr)) return NULL;
    hr = IInspectable_QueryInterface(object, &IID_IXmlDocument, (void **)&doc);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IInspectable_Release(object);
    return doc;
}

#define check_class_name(a, b) check_class_name_(__LINE__, a, b)
static void check_class_name_(unsigned int line, void *iface, const WCHAR *expected)
{
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName((IInspectable *)iface, &name);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(hstr(name), expected), "got %s.\n", debugstr_w(hstr(name)));
    WindowsDeleteString(name);
}

#define check_xml(a, b, c) check_xml_(__LINE__, a, b, c)
static void check_xml_(unsigned int line, void *iface, const WCHAR *xml, const WCHAR *text)
{
    IXmlNodeSerializer *serializer;
    HSTRING str = NULL;
    HRESULT hr;

    hr = IInspectable_QueryInterface((IInspectable *)iface, &IID_IXmlNodeSerializer, (void **)&serializer);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IXmlNodeSerializer_GetXml(serializer, &str);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(hstr(str), xml), "got xml %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    str = NULL;
    hr = IXmlNodeSerializer_get_InnerText(serializer, &str);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(hstr(str), text), "got text %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    IXmlNodeSerializer_Release(serializer);
}

#define check_select(a, b, c, d) check_select_(__LINE__, a, b, c, d)
static void check_select_(unsigned int line, IXmlNodeSelector *selector, const WCHAR *xpath, HRESULT expected_hr,
                          BOOL found)
{
    IXmlNode *node = (void *)0xdeadbeef;
    HSTRING str = NULL;
    HRESULT hr;

    if (*xpath) str = create_hstring(xpath);
    hr = IXmlNodeSelector_SelectSingleNode(selector, str, &node);
    ok_(__FILE__, line)(hr == expected_hr, "%s: got hr %#lx.\n", debugstr_w(xpath), hr);
    ok_(__FILE__, line)(found ? node && node != (void *)0xdeadbeef : !node, "%s: got node %p.\n",
                        debugstr_w(xpath), node);
    if (node && node != (void *)0xdeadbeef) IXmlNode_Release(node);
    WindowsDeleteString(str);
}

#define check_node_value(a, b) check_node_value_(__LINE__, a, b)
static void check_node_value_(unsigned int line, void *iface, const WCHAR *expected)
{
    IInspectable *value = (void *)0xdeadbeef;
    IPropertyValue *propval;
    PropertyType type;
    IXmlNode *node;
    HSTRING str;
    HRESULT hr;

    hr = IInspectable_QueryInterface((IInspectable *)iface, &IID_IXmlNode, (void **)&node);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IXmlNode_get_NodeValue(node, &value);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    IXmlNode_Release(node);
    if (!expected)
    {
        ok_(__FILE__, line)(!value, "got value %p.\n", value);
        return;
    }
    ok_(__FILE__, line)(value && value != (void *)0xdeadbeef, "got value %p.\n", value);
    if (!value || value == (void *)0xdeadbeef) return;
    hr = IInspectable_QueryInterface(value, &IID_IPropertyValue, (void **)&propval);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IPropertyValue_get_Type(propval, &type);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(type == PropertyType_String, "got type %d.\n", type);
    str = NULL;
    hr = IPropertyValue_GetString(propval, &str);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!wcscmp(hstr(str), expected), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    IPropertyValue_Release(propval);
    IInspectable_Release(value);
}

#define check_list(a, b, c) check_list_(__LINE__, a, b, c)
static void check_list_(unsigned int line, IXmlNodeList *list, UINT32 expected_length, const WCHAR **names)
{
    IXmlNode *node;
    UINT32 i, length = 0xdeadbeef;
    HSTRING name;
    HRESULT hr;

    hr = IXmlNodeList_get_Length(list, &length);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(length == expected_length, "got length %u.\n", length);
    for (i = 0; i < length && i < expected_length; i++)
    {
        node = NULL;
        hr = IXmlNodeList_Item(list, i, &node);
        ok_(__FILE__, line)(hr == S_OK && node, "item %u: got hr %#lx, node %p.\n", i, hr, node);
        if (!node) continue;
        name = NULL;
        hr = IXmlNode_get_NodeName(node, &name);
        ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
        ok_(__FILE__, line)(!wcscmp(hstr(name), names[i]), "item %u: got %s.\n", i, debugstr_w(hstr(name)));
        WindowsDeleteString(name);
        IXmlNode_Release(node);
    }
    node = (void *)0xdeadbeef;
    hr = IXmlNodeList_Item(list, 100, &node);
    ok_(__FILE__, line)(hr == S_OK, "got hr %#lx.\n", hr);
    ok_(__FILE__, line)(!node, "got node %p.\n", node);
    check_interface_(line, list, &IID_IXmlNodeList, TRUE);
    check_interface_(line, list, &IID_IAgileObject, TRUE);
    check_class_name_(line, list, L"Windows.Data.Xml.Dom.XmlNodeList");
}

/* The install notification of UA Connect's cloud helper (UAAuth.dll, version 1.11.2), which
 * selects the two text elements with XPath and sets their inner text. */
static const WCHAR toast_xml[] =
    L"    <toast>        <visual>            <binding template=\"ToastGeneric\">                <text></text>"
    L"                <text></text>            </binding>        </visual>    </toast>";

static void test_toast_document(void)
{
    static const WCHAR *binding_children[] = {L"#text", L"text", L"#text", L"text", L"#text"};
    static const WCHAR *text_elements[] = {L"text", L"text"};
    static const WCHAR toast_result[] =
        L"<toast launch=\"action=viewConversation&amp;conversationId=9813\">        <visual>"
        L"            <binding template=\"ToastGeneric\">                <text>Title</text>"
        L"                <text>Body</text>            </binding>        </visual>    </toast>";
    static const WCHAR toast_text[] =
        L"                                    Title                Body                        ";
    IXmlNodeSerializer *serializer;
    IXmlNodeSelector *selector;
    IXmlNode *node, *node2;
    IXmlNodeList *list;
    IXmlElement *element;
    IXmlDocument *doc, *doc2;
    IXmlDocumentIO *io;
    HSTRING str, str2, value;
    NodeType type;
    HRESULT hr;

    if (!(doc = create_document()))
    {
        win_skip("XmlDocument not registered, skipping.\n");
        return;
    }
    hr = IXmlDocument_QueryInterface(doc, &IID_IXmlDocumentIO, (void **)&io);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IXmlDocument_QueryInterface(doc, &IID_IXmlNodeSelector, (void **)&selector);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_class_name(doc, L"Windows.Data.Xml.Dom.XmlDocument");
    check_interface(doc, &IID_IXmlDocumentIO2, TRUE);
    check_interface(doc, &IID_IXmlElement, FALSE);

    element = (void *)0xdeadbeef;
    hr = IXmlDocument_get_DocumentElement(doc, &element);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!element, "got element %p.\n", element);
    check_xml(doc, L"", L"");
    check_select(selector, L"//text", S_OK, FALSE);

    str = create_hstring(toast_xml);
    hr = IXmlDocumentIO_LoadXml(io, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);

    element = NULL;
    hr = IXmlDocument_get_DocumentElement(doc, &element);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!!element, "got NULL element.\n");
    check_interface(element, &IID_IXmlElement, TRUE);
    check_interface(element, &IID_IXmlNode, TRUE);
    check_interface(element, &IID_IXmlNodeSelector, TRUE);
    check_interface(element, &IID_IXmlNodeSerializer, TRUE);
    check_interface(element, &IID_IAgileObject, TRUE);
    check_interface(element, &IID_IXmlDocument, FALSE);
    check_interface(element, &IID_IXmlAttribute, FALSE);
    check_class_name(element, L"Windows.Data.Xml.Dom.XmlElement");

    str = NULL;
    hr = IXmlElement_get_TagName(element, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str), L"toast"), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);

    str = create_hstring(L"launch");
    value = create_hstring(L"action=viewConversation&conversationId=9813");
    hr = IXmlElement_SetAttribute(element, str, value);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    str2 = NULL;
    hr = IXmlElement_GetAttribute(element, str, &str2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str2), hstr(value)), "got %s.\n", debugstr_w(hstr(str2)));
    WindowsDeleteString(str2);
    WindowsDeleteString(value);
    WindowsDeleteString(str);

    str = create_hstring(L"missing");
    str2 = (void *)0xdeadbeef;
    hr = IXmlElement_GetAttribute(element, str, &str2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!str2, "got %p.\n", str2);
    WindowsDeleteString(str);

    str = create_hstring(L"//text[1]");
    node = NULL;
    hr = IXmlNodeSelector_SelectSingleNode(selector, str, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!!node, "got NULL node.\n");
    WindowsDeleteString(str);
    hr = IXmlNode_get_NodeType(node, &type);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(type == NodeType_ElementNode, "got type %d.\n", type);
    check_interface(node, &IID_IXmlElement, TRUE);
    hr = IXmlNode_QueryInterface(node, &IID_IXmlNodeSerializer, (void **)&serializer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    str = create_hstring(L"Title");
    hr = IXmlNodeSerializer_put_InnerText(serializer, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_xml(node, L"<text>Title</text>", L"Title");
    IXmlNodeSerializer_Release(serializer);
    IXmlNode_Release(node);

    str = create_hstring(L"//text[2]");
    node = NULL;
    hr = IXmlNodeSelector_SelectSingleNode(selector, str, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!!node, "got NULL node.\n");
    WindowsDeleteString(str);
    hr = IXmlNode_QueryInterface(node, &IID_IXmlNodeSerializer, (void **)&serializer);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    str = create_hstring(L"Body");
    hr = IXmlNodeSerializer_put_InnerText(serializer, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    IXmlNodeSerializer_Release(serializer);
    IXmlNode_Release(node);

    check_select(selector, L"//text[3]", S_OK, FALSE);
    check_select(selector, L"//nothing", S_OK, FALSE);
    check_select(selector, L"", E_FAIL, FALSE);
    check_select(selector, L"//[", E_FAIL, FALSE);
    check_xml(doc, toast_result, toast_text);
    check_xml(element, toast_result, toast_text);

    str = create_hstring(L"//binding");
    node = NULL;
    hr = IXmlNodeSelector_SelectSingleNode(selector, str, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    list = NULL;
    hr = IXmlNode_get_ChildNodes(node, &list);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_list(list, ARRAY_SIZE(binding_children), binding_children);
    IXmlNodeList_Release(list);
    node2 = NULL;
    hr = IXmlNode_get_FirstChild(node, &node2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IXmlNode_get_NodeType(node2, &type);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(type == NodeType_TextNode, "got type %d.\n", type);
    IXmlNode_Release(node2);
    node2 = NULL;
    hr = IXmlNode_get_NextSibling(node, &node2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!!node2, "got NULL node.\n");
    IXmlNode_Release(node2);
    check_node_value(node, NULL);
    IXmlNode_Release(node);

    str = create_hstring(L"text");
    list = NULL;
    hr = IXmlDocument_GetElementsByTagName(doc, str, &list);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_list(list, ARRAY_SIZE(text_elements), text_elements);
    IXmlNodeList_Release(list);
    WindowsDeleteString(str);

    str = create_hstring(L"//text");
    list = NULL;
    hr = IXmlNodeSelector_SelectNodes(selector, str, &list);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_list(list, ARRAY_SIZE(text_elements), text_elements);
    IXmlNodeList_Release(list);
    WindowsDeleteString(str);

    hr = IXmlElement_QueryInterface(element, &IID_IXmlNode, (void **)&node2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    node = NULL;
    hr = IXmlNode_get_ParentNode(node2, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    hr = IXmlNode_get_NodeType(node, &type);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(type == NodeType_DocumentNode, "got type %d.\n", type);
    IXmlNode_Release(node);
    doc2 = NULL;
    hr = IXmlNode_get_OwnerDocument(node2, &doc2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!!doc2, "got NULL document.\n");
    IXmlDocument_Release(doc2);
    check_node_value(node2, NULL);
    IXmlNode_Release(node2);

    hr = IXmlDocument_QueryInterface(doc, &IID_IXmlNode, (void **)&node2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    node = (void *)0xdeadbeef;
    hr = IXmlNode_get_ParentNode(node2, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!node, "got node %p.\n", node);
    doc2 = (void *)0xdeadbeef;
    hr = IXmlNode_get_OwnerDocument(node2, &doc2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!doc2, "got document %p.\n", doc2);
    str = NULL;
    hr = IXmlNode_get_NodeName(node2, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str), L"#document"), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    hr = IXmlNode_get_NodeType(node2, &type);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(type == NodeType_DocumentNode, "got type %d.\n", type);
    check_node_value(node2, NULL);
    IXmlNode_Release(node2);

    IXmlElement_Release(element);

    /* A failed load leaves an empty document. */
    str = create_hstring(L"<toast>");
    hr = IXmlDocumentIO_LoadXml(io, str);
    /* The msxml3 parser of Wine 12.0 reports an unexpected end of input. */
    todo_wine_if(hr == 0xc00ce559 /* XML_E_UNEXPECTEDEOF */)
    ok(hr == 0xc00ce553 /* XML_E_UNCLOSEDTAG */, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    element = (void *)0xdeadbeef;
    hr = IXmlDocument_get_DocumentElement(doc, &element);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!element, "got element %p.\n", element);
    str = create_hstring(L"<a><b/></a><c/>");
    hr = IXmlDocumentIO_LoadXml(io, str);
    /* The msxml3 parser of Wine 12.0 takes a second root element. */
    todo_wine_if(hr == S_OK)
    ok(hr == 0xc00ce555 /* XML_E_MULTIPLEROOTS */, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    str = create_hstring(L"");
    hr = IXmlDocumentIO_LoadXml(io, str);
    ok(hr == 0xc00ce558 /* XML_E_MISSINGROOT */, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    hr = IXmlDocumentIO_LoadXml(io, NULL);
    ok(hr == 0xc00ce558 /* XML_E_MISSINGROOT */, "got hr %#lx.\n", hr);

    str = create_hstring(L"<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<a  x = 'y'>\r\n  <b>t</b>\r\n</a>\r\n");
    hr = IXmlDocumentIO_LoadXml(io, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_xml(doc, L"<?xml version=\"1.0\"?><a x=\"y\">\r\n  <b>t</b>\r\n</a>", L"\n  t\n");

    IXmlNodeSelector_Release(selector);
    IXmlDocumentIO_Release(io);
    IXmlDocument_Release(doc);
}

static void test_node_types(void)
{
    IXmlProcessingInstruction *pi;
    IXmlDocumentFragment *fragment;
    IXmlEntityReference *entref;
    IXmlCDataSection *cdata;
    IXmlCharacterData *chardata;
    IXmlAttribute *attr, *previous;
    IXmlComment *comment;
    IXmlElement *element, *element2;
    IXmlDocument *doc;
    IXmlText *text;
    IXmlNode *node, *node2;
    HSTRING str, str2;
    boolean specified;
    UINT32 length;
    HRESULT hr;

    if (!(doc = create_document()))
    {
        win_skip("XmlDocument not registered, skipping.\n");
        return;
    }

    str = create_hstring(L"e");
    hr = IXmlDocument_CreateElement(doc, str, &element);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_interface(element, &IID_IXmlText, FALSE);
    check_interface(element, &IID_IXmlCharacterData, FALSE);
    check_xml(element, L"<e/>", L"");
    element2 = (void *)0xdeadbeef;
    hr = IXmlDocument_CreateElement(doc, NULL, &element2);
    ok(hr == E_FAIL, "got hr %#lx.\n", hr);
    ok(!element2, "got element %p.\n", element2);
    str = create_hstring(L"1x");
    element2 = (void *)0xdeadbeef;
    hr = IXmlDocument_CreateElement(doc, str, &element2);
    todo_wine ok(hr == 0xc00cf005, "got hr %#lx.\n", hr);
    todo_wine_if(element2) ok(!element2, "got element %p.\n", element2);
    if (SUCCEEDED(hr) && element2) IXmlElement_Release(element2);
    WindowsDeleteString(str);

    str = create_hstring(L"a");
    hr = IXmlDocument_CreateAttribute(doc, str, &attr);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_class_name(attr, L"Windows.Data.Xml.Dom.XmlAttribute");
    str = NULL;
    hr = IXmlAttribute_get_Name(attr, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str), L"a"), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    str = (void *)0xdeadbeef;
    hr = IXmlAttribute_get_Value(attr, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!str, "got %p.\n", str);
    specified = 0xcc;
    hr = IXmlAttribute_get_Specified(attr, &specified);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(specified == TRUE, "got %d.\n", specified);
    str = create_hstring(L"v");
    hr = IXmlAttribute_put_Value(attr, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_node_value(attr, L"v");
    check_xml(attr, L"a=\"v\"", L"v");
    previous = (void *)0xdeadbeef;
    hr = IXmlElement_SetAttributeNode(element, attr, &previous);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!previous, "got %p.\n", previous);
    check_xml(element, L"<e a=\"v\"/>", L"");
    IXmlAttribute_Release(attr);

    str = create_hstring(L"t");
    hr = IXmlDocument_CreateTextNode(doc, str, &text);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_interface(text, &IID_IXmlText, TRUE);
    check_interface(text, &IID_IXmlCharacterData, TRUE);
    check_interface(text, &IID_IXmlNodeSelector, TRUE);
    check_interface(text, &IID_IXmlComment, FALSE);
    check_interface(text, &IID_IXmlCDataSection, FALSE);
    check_interface(text, &IID_IXmlElement, FALSE);
    check_class_name(text, L"Windows.Data.Xml.Dom.XmlText");
    hr = IXmlText_QueryInterface(text, &IID_IXmlCharacterData, (void **)&chardata);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    length = 0xdeadbeef;
    hr = IXmlCharacterData_get_Length(chardata, &length);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(length == 1, "got %u.\n", length);
    str = create_hstring(L"ext");
    hr = IXmlCharacterData_AppendData(chardata, str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    str = NULL;
    hr = IXmlCharacterData_get_Data(chardata, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str), L"text"), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    IXmlCharacterData_Release(chardata);
    check_node_value(text, L"text");
    hr = IXmlText_QueryInterface(text, &IID_IXmlNode, (void **)&node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    str = NULL;
    hr = IXmlNode_get_NodeName(node, &str);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    ok(!wcscmp(hstr(str), L"#text"), "got %s.\n", debugstr_w(hstr(str)));
    WindowsDeleteString(str);
    hr = IXmlElement_QueryInterface(element, &IID_IXmlNode, (void **)&node2);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    IXmlNode_AddRef(node);
    hr = IXmlNode_AppendChild(node2, node, &node);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_xml(element, L"<e a=\"v\">text</e>", L"text");
    IXmlNode_Release(node);
    IXmlNode_Release(node2);
    IXmlText_Release(text);

    str = create_hstring(L"c");
    hr = IXmlDocument_CreateComment(doc, str, &comment);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_interface(comment, &IID_IXmlComment, TRUE);
    check_interface(comment, &IID_IXmlCharacterData, TRUE);
    check_interface(comment, &IID_IXmlText, FALSE);
    check_class_name(comment, L"Windows.Data.Xml.Dom.XmlComment");
    check_xml(comment, L"<!--c-->", L"c");
    IXmlComment_Release(comment);

    str = create_hstring(L"d");
    hr = IXmlDocument_CreateCDataSection(doc, str, &cdata);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str);
    check_interface(cdata, &IID_IXmlCDataSection, TRUE);
    check_interface(cdata, &IID_IXmlText, TRUE);
    check_interface(cdata, &IID_IXmlCharacterData, TRUE);
    check_class_name(cdata, L"Windows.Data.Xml.Dom.XmlCDataSection");
    IXmlCDataSection_Release(cdata);

    str = create_hstring(L"pi");
    str2 = create_hstring(L"data");
    hr = IXmlDocument_CreateProcessingInstruction(doc, str, str2, &pi);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    WindowsDeleteString(str2);
    WindowsDeleteString(str);
    check_interface(pi, &IID_IXmlProcessingInstruction, TRUE);
    check_class_name(pi, L"Windows.Data.Xml.Dom.XmlProcessingInstruction");
    check_xml(pi, L"<?pi data?>", L"data");
    IXmlProcessingInstruction_Release(pi);

    hr = IXmlDocument_CreateDocumentFragment(doc, &fragment);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_interface(fragment, &IID_IXmlDocumentFragment, TRUE);
    check_interface(fragment, &IID_IXmlNodeSelector, TRUE);
    check_class_name(fragment, L"Windows.Data.Xml.Dom.XmlDocumentFragment");
    IXmlDocumentFragment_Release(fragment);

    str = create_hstring(L"ent");
    hr = IXmlDocument_CreateEntityReference(doc, str, &entref);
    ok(hr == S_OK, "got hr %#lx.\n", hr);
    check_interface(entref, &IID_IXmlEntityReference, TRUE);
    check_class_name(entref, L"Windows.Data.Xml.Dom.XmlEntityReference");
    IXmlEntityReference_Release(entref);
    WindowsDeleteString(str);

    IXmlElement_Release(element);
    IXmlDocument_Release(doc);
}

START_TEST(winrt)
{
    HRESULT hr;

    hr = RoInitialize(RO_INIT_MULTITHREADED);
    ok(hr == S_OK, "RoInitialize() failed: %#lx.\n", hr);

    test_IXmlDocumentStatics();
    test_CreateAttributeNS();
    test_toast_document();
    test_node_types();

    RoUninitialize();
}
